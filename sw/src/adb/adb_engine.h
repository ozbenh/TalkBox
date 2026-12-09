#ifndef __ADB_ENGINE_H
#define __ADB_ENGINE_H

/*
 * The ADB engine
 *
 * Implements the protocol above the line driver (adb_line_pio.h). The two call each
 * other, there is no clean layering here.
 *
 * ADB device models register with the engine with add(). The engine then handles
 * address assignment, and all Talk from Registers at interrupts time. Listen's
 * just update some state in the device to be noticed at the next poll. This avoids
 * device models operating at interrupt time, with the risk of missing consecutive
 * listen's to the same register if the poll loop is somewhat delayed. If that becomes
 * a problem we could add an interrupt callback to the device, but so far it is not.
 *
 * For SRQ: The devices just populate their r0 via the post_r0() helper (in the
 * Adb::Device base class) which sets a flag which the engine checks at each
 * command. The engine will then automatically sends SRQs when appropriate.
 *
 * Note: The collision handling for multiple devices that we own that haven't got
 * their final address: the first device in the list answers.
 */

#include <atomic>
#include <cstdint>

#include "tdl_common.h"
#include "tdl_shared_word.h"

#include "adb_device.h"
#include "adb_line_pio.h"
#include "adb_recorder.h"

namespace Adb {

	class Engine {
		friend class LineDriverPio;
		friend class RecordPlayer;

	public:
		/* The max number of supported ADB devices, each with a ready and a
		 * reset bit in the shared word, and named in 3 bits in the recorder's
		 * events. TBD: 8 is a bit overkill...
		 */
		static const unsigned int MAX_DEVICES = 8;

		/* Some statistics TBD: Add option to compile them out ? */
		struct Stats {
			uint32_t	attentions;
			uint32_t	resets;		/* bus resets */
			uint32_t	odd_lows;	/* 1.5 to 2 ms: ignored */
			uint32_t	commands;
			uint32_t	decode_errors;
			uint32_t	listen_errors;	/* bad Listen data to us */
			uint32_t	replies;	/* all sent */
			uint32_t	collisions;
			uint32_t	lost_words;	/* two receiver words of one level */
			uint32_t	srqs;		/* done by us */
			uint32_t	cancels;	/* replies armed, then given up */
			uint32_t	late_arms;	/* armed after the stop bit: given up */
			uint32_t	deadlines;	/* replies not over in time: never */
			uint32_t	self_check;	/* sent, but not seen: never */
		};

		/* Create the engine, pass it the line driver */
		Engine(LineDriverPio *line);

		/* Register a device. Must be done before start() */
		void		add(Device *dev);

		/* Starts the engine & line driver. The driver must have been
		 * configured before hand. This needs to be called on the core that
		 * will be taking the interrupts.
		 */
		void		start();

		/* Misc */
		inline unsigned int device_count() const	{ return m_count; }
		inline const Device *device(unsigned int i) const { return m_devs[i]; }
		inline const Stats *stats() const		{ return &m_stats; }

		/* Transmitting stops if the self-check finds a reply sent that the
		 * receiver didn't see (a hardware fault), until clear_tx_fault()
		 */
		inline bool	tx_fault() const		{ return m_tx_fault; }
		void		clear_tx_fault();

		/* The bus state: down at reset (which is also what we see when the Mac
		 * is off as the bus isn't pulled up), up at the first command after.
		 */
		inline bool	bus_up() const			{ return m_bus_up; }

		/* The flight recorder, for the application to read (adb_recorder.h) */
		inline Recorder *recorder()			{ return &m_rec; }

	private:
		/* The line driver's handlers, called at interrupts or alarms.
		 * rx_word() is called for each receiver word, then tx_result()
		 * for each transmitter result, from the PIO's interrupt;
		 * alarm() is called when the alarm's target is reached.
		 */
		void		rx_word(uint32_t word);
		void		tx_result(uint32_t result);
		void		alarm();

		/* A low shorter than this, in us, is a 1, else a 0. The recorder's
		 * decoder (RecordPlayer) uses it too.
		 * TBD: Do we want some kind of hysteresis and treat something "in the
		 * middle" as an error / abort ?
		 */
		static const unsigned int BIT_ONE_MAX = 50;

		/* Our main state machine */
		enum State {
			State_WaitAttention,	/* waiting an attention */
			State_Sync,		/* the high after the attention */
			State_Command,		/* receiving the 8 command bits */
			State_AfterCommand,	/* at transition to bit 8's high */
			State_Listen,		/* receiving Listen data */
			State_Talk,		/* our reply, sent or armed */
			State_Ignore,		/* someone else's transaction */
			State_Reset,		/* a reset, done: ignoring the line until its rise */
		};
		State		m_state;

		/* An ADB command */
		enum AdbCommand {
			Cmd_SendReset,	/* Spec says this should never happen */
			Cmd_Flush,
			Cmd_Listen,
			Cmd_Talk,
			Cmd_Reserved
		};
		/* Decode an ADB command byte */
		inline AdbCommand decode_cmd(uint8_t cmd, uint8_t *addr = nullptr,
					     uint8_t *reg = nullptr)
			{
				if (reg)
					*reg = cmd & 3;
				if (addr)
					*addr = cmd >> 4;
				if ((cmd & 0xf) == 0)
					return Cmd_SendReset;
				else if ((cmd & 0xf) == 1)
					return Cmd_Flush;
				else if ((cmd & 0xc) == 0x8)
					return Cmd_Listen;
				else if ((cmd & 0xc) == 0xc)
					return Cmd_Talk;
				return Cmd_Reserved;
			}

		/* The recorder's events */
		enum Event {
			Event_Arm,		/* a reply armed: device << 9 | reg << 7 | Tlt / 2 */
			Event_SRQ,		/* ours, started: the devices wanting it, a bit each */
			Event_Cancel,		/* a reply given up: why (AbortReason) */
			Event_LateArm,
			Event_SelfCheck,
			Event_LostWord,
			Event_DecodeError,	/* why (AbortReason) */
			Event_Listen,		/* Listen data delivered: device << 8 | reg */
			Event_ListenError,
			Event_Reset,		/* 0: the bus, 1: SendReset */
			Event_Flush,		/* device */
			Event_OddLow,
			Event_Command,		/* to one of ours: device << 8 | command */
			Event_Bus,		/* 0: down (the line held low), 1: up */
		};

		/* Log an event into the flight recorder */
		inline void	event(Event ev, unsigned int detail = 0)
		{
			m_rec.record(m_state, Recorder::REC_EVENT,
				     ev << 12 | (detail & 0xfff));
		}
		/* Log a time stamp in the flight recorder (on each attention, and
		 * at each "still low" and "still high")
		 */
		void		time_stamp();

		/* Reasons for aborting a transaction */
		enum AbortReason {
			Abort_Idle,	/* the transaction over, a still high */
			Abort_Attention,
			Abort_OddLow,
			Abort_Bit,	/* a bit's low or high out of range */
			Abort_Stop,	/* the stop bit out of range */
			Abort_Deadline,
			Abort_Sync,	/* a low before the sync's end */
		};

		/* The current alarm kind */
		enum AlarmKind {
			Alarm_None,
			Alarm_SRQ,	/* the SRQ's end */
			Alarm_Deadline,	/* the reply's deadline */
		};

		/* The "events" from the Rx line driver */
		void		still_high();
		void		still_low();
		void		low_ended(uint32_t word);
		void		high_ended(uint32_t us);

		/* Internal sauce */
		void		give_up(AbortReason why);
		void		command(uint8_t cmd);
		bool		do_talk(Device *d, unsigned int reg);
		void		do_listen(const uint8_t *data, unsigned int len);
		void		handle_r3(Device *d, const uint8_t *data);
		void		do_reset(Device *d);
		void		do_flush(Device *d);
		void		end_srq();
		void		stop_tx();
		void		cancel_talk(AbortReason why);
		void		listen_end();
		void		tx_done(Device *d, uint32_t result);
		void		set_alarm(uint32_t at);
		void		bus_reset();
		void		bus_down(unsigned int why);

		/* Return the first device at an address and in "all" a bitmap of
		 * all devices for that address.
		 */
		Device *	match_address(unsigned int address, uint32_t *all) const;

		LineDriverPio *	m_line;
		Device *	m_devs[MAX_DEVICES];
		unsigned int	m_count;
		Stats		m_stats;

		/* Shared atomic bitmap, shared with the device models.
		 *
		 * Bits  0 to 15: a device's R0 stage ready (its SRQ pending);
		 * Bits 16 to 31: a reset or a Flush the device hasn't taken
		 */
		Tdl::SharedBits	m_bits;

		/* Bit of the devices with SRQ reporting enabled */
		uint32_t	m_srq_enabled;

		/* The last rx word obtained from the line driver */
		uint32_t	m_last_rx_word;

		/* The "still low" words of this low, and their total in us */
		unsigned int	m_still_lows;
		uint32_t	m_still_us;

		/* The current ADB command byte */
		uint8_t		m_cmd;

		/* Bit counter for commands and datas */
		unsigned int	m_nbits;	/* of the command, or of the data */
		/* A bit of the data frame was out of range */
		bool		m_frame_bad;

		/* Bitmap of devices matching the current command address */
		uint32_t	m_targets;
		/* Register for the current command */
		uint8_t		m_reg;
		/* Listen data: start bit, up to 8 bytes, stop bit */
		uint8_t		m_data[9];

		/* Talk replies: talking device and register */
		Device *	m_talking;
		unsigned int	m_talk_reg;
		/* Talk deadline in us */
		uint32_t	m_deadline;
		/* # Of bits in a talk reply (used for flight record, TBD: Maybe remove
		 * this and record at the beginning of the reply instead).
		 */
		unsigned int	m_talk_bits;

		/* Non-0 if we are sending an SRQ (contains a bitmap of devices
		 * wanting an SRQ and having it enabled for logging purposes)
		 */
		uint32_t	m_srq_on;

		/* State of our alarm */
		enum AlarmKind	m_alarm;

		/* General housekeeping */
		bool		m_tx_fault;
		bool		m_started;

		volatile bool	m_bus_up;

		Recorder	m_rec;
	};

};

#endif /* __ADB_ENGINE_H */
