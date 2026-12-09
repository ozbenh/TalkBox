#ifndef __ADB_RECORDER_H
#define __ADB_RECORDER_H

/*
 * The flight recorder: what the engine (adb_engine.h) saw and did, for the application to
 * decode, live (Log) or after the fact (RecordPlayer::dump()). A debug feature: with ADB_RECORDER 0
 * (production builds), record() does nothing, and there is no ring, no decoder and no dump.
 * The log then prints nothing.
 *
 * A ring between two contexts: the ADB interrupts record (one writer), the application reads
 * (one reader). When it is full, an entry is dropped and counted lost: the reader frees room as
 * it reads.
 *
 * An entry: state << 24 | source << 20 | data (20 bits). The state is the engine's when the
 * input arrived; what an input caused comes before it (the time-critical action first, then
 * the record).
 */

#include <atomic>
#include <cstdint>
#include <cstdio>

#include "tdl_common.h"
#include "tdl_poll.h"

#ifndef ADB_RECORDER
#define ADB_RECORDER		1
#endif

namespace Adb {

	class Engine;

	class Recorder {
	public:
		static const unsigned int SIZE = 4096;	/* 16 kB, a power of 2 */

		enum Source {
			REC_RX,		/* bit 18 not measured (an idle high, a reset's
					 * low), bit 17 a still word, bit 16 the level
					 * counted (1: high), 15-0 the length in us
					 * (saturated, 0 if not known) */
			REC_TX,		/* the reply's bits << 12 | the transmitter's
					 * result, 12 bits */
			REC_ALARM,	/* what it was for */
			REC_TIME_LO,	/* the 1 us timer, at attentions and still words */
			REC_TIME_HI,
			REC_EVENT,	/* event << 12 | detail */
		};

#if ADB_RECORDER
		Recorder() : m_head(0), m_tail(0), m_lost(0) { }

		/* The ADB interrupts' */
		inline void	record(unsigned int state, unsigned int source, uint32_t data)
		{
			uint32_t h = m_head.load(std::memory_order_relaxed);

			if (h - m_tail.load(std::memory_order_acquire) >= SIZE) {
				m_lost.store(m_lost.load(std::memory_order_relaxed) + 1,
					     std::memory_order_relaxed);
				return;
			}
			m_buf[h % SIZE] = state << 24 | source << 20 | (data & 0xfffff);
			m_head.store(h + 1, std::memory_order_release);
		}

		/* The reader's. The oldest entry, taken; false if there is none */
		inline bool	read(uint32_t *e)
		{
			uint32_t t = m_tail.load(std::memory_order_relaxed);

			if (t == m_head.load(std::memory_order_acquire))
				return false;
			*e = m_buf[t % SIZE];
			m_tail.store(t + 1, std::memory_order_release);
			return true;
		}
		/* The entries waiting, and the ith of them (oldest first), left
		 * there; all of them dropped
		 */
		inline unsigned int count() const
		{
			return m_head.load(std::memory_order_acquire) -
			       m_tail.load(std::memory_order_relaxed);
		}
		inline uint32_t	entry(unsigned int i) const
			{ return m_buf[(m_tail.load(std::memory_order_relaxed) + i) % SIZE]; }
		inline void	clear()
		{
			m_tail.store(m_head.load(std::memory_order_acquire),
				     std::memory_order_release);
		}
		/* Entries dropped, the ring full */
		inline uint32_t	lost() const	{ return m_lost.load(std::memory_order_relaxed); }

	private:
		std::atomic<uint32_t> m_head;	/* the writer's */
		std::atomic<uint32_t> m_tail;	/* the reader's */
		std::atomic<uint32_t> m_lost;	/* the writer's */
		uint32_t	m_buf[SIZE];
#else
		inline void	record(unsigned int, unsigned int, uint32_t) { }
#endif
	};

#if ADB_RECORDER
	/* Decodes recorder entries into lines of text, as they come: all of them (dump()), or our
	 * devices' log ("[adb]" lines: commands to them but the Talk R0s they had nothing for,
	 * replies, collisions, the bytes sent and Listened, SRQs, errors, resets). It names the
	 * devices as the engine has them. Our devices' log goes to the file given, or with none
	 * to the log (tdl_log.h), at the debug level.
	 */
	class RecordPlayer {
	public:
		RecordPlayer(const Engine *engine, bool all);
		/* Start again from nothing, at the next entry read, with now as the time
		 * until the next stamp
		 */
		void		reset();
		void		entry(uint32_t e, FILE *f);
		/* What is still held */
		void		end(FILE *f);

		/* The engine's recorder entries waiting, decoded (and left there), one line
		 * each: the levels on the line (ours too) with the commands and data they make,
		 * our replies, SRQs, alarms and events
		 */
		static void	dump(const Engine *engine, FILE *f);

	private:
		void		input(uint32_t e, FILE *f);
		void		events(FILE *f);
		void		frame(FILE *f);
		void		line(FILE *f, unsigned int state, const char *what, bool input);
		const char *	dev_name(unsigned int dev) const;

		const Engine *	m_engine;
		bool		m_all;
		/* Time: the levels' lengths added up, set again at stamps */
		uint64_t	m_t;
		/* Events and stamps, until the input they came with */
		uint32_t	m_held[16];
		unsigned int	m_nheld;
		/* The command being decoded, and the data frame */
		uint8_t		m_cmd;
		unsigned int	m_cmd_bits;
		uint8_t		m_bits[9];
		unsigned int	m_nbits;
		unsigned int	m_frame_state;
		bool		m_frame_told;	/* in the log already */
		bool		m_frame_collided; /* our reply lost to another */
	};
#endif

	/* The live log, a poller in the application's loop: it reads the engine's recorder,
	 * decodes our devices' log and puts it in the log, a few entries each poll so that the
	 * loop keeps going. It tells the entries lost when the ring was full.
	 *
	 * With ADB's level below debug, where its lines don't show, it drops the entries
	 * without decoding them, and starts the decoder again when the level goes up. The
	 * engine records all the time: that costs it little, and a recording on/off switch
	 * would only save the ring's few stores per entry.
	 */
	class Log : public Tdl::Poller {
	public:
		/* Entries read each poll, at most. A poll of the loop can take 25 ms or more (a
		 * whole frame to the display over I2C), and most entries print nothing, so it
		 * reads an eighth of the ring.
		 */
		static const unsigned int PER_POLL = Recorder::SIZE / 8;

		Log(Engine *engine);

		virtual void	poll() override;

#if ADB_RECORDER
	private:
		Engine *	m_engine;
		RecordPlayer	m_decoder;
		uint32_t	m_lost;
#endif
	};

};

#endif /* __ADB_RECORDER_H */
