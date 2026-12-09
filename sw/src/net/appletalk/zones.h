#ifndef __AT_ZONES_H
#define __AT_ZONES_H

/*
 * The internet's zones, which the box shows the Mac on the cable as its router: the
 * list the Wi-Fi router gives for ZIP GetZoneList, over ATP.
 *
 * When the Wi-Fi network is ready (NetInfo), ask() fetches the list from its router: a
 * request from the box's ZIP client socket (SOCKET) to the router's ZIP socket, for the
 * zones from index 1, and from where the last response ended after it, until a
 * response says it holds the last zone. A request goes again EVERY_US after it, up to
 * TRIES times; then the box keeps what it has. Without a router, the list is empty.
 *
 * The names sit one after the other, each a length byte then the characters, in BYTES:
 * a longer list is cut at the last name that fits.
 *
 * The caller feeds it the DDP packets that arrive, and polls it, from one loop, passing
 * the time; it sends through EthDev, with Skbs from the pool it was given.
 */

#include <cstdint>

#include "net/skb.h"
#include "at.h"
#include "aarp.h"
#include "netinfo.h"

namespace At {

	class ZoneList {
	public:
		static const unsigned int BYTES = 512;
		static const unsigned int TRIES = 5;
		static const uint64_t EVERY_US = 1000000;
		static const uint8_t SOCKET = 0x80;

		enum State {
			State_Off,
			State_Asking,
			State_Known,
		};

		ZoneList(SkbPool *pool, Aarp::Resolver *aarp, NetInfo *info);

		/* Start with no zones, with the box's Ethernet address; stop() forgets them */
		void		start(const uint8_t mac[6]);
		void		stop();

		/* Fetch the list again, from NetInfo's router: call it each time NetInfo
		 * becomes ready
		 */
		void		ask(uint64_t now);

		/* Handle a DDP packet from Wi-Fi: skb's data is its long header, which
		 * Ddp::check_long() passed. Return true if it was a response to the box's
		 * request, which it reads; the caller frees skb.
		 */
		bool		input(Skb *skb, uint64_t now);

		/* Ask again, or give up */
		void		poll(uint64_t now);

		inline State	state() const		{ return m_state; }
		inline unsigned int count() const	{ return m_count; }

		/* Return the names, one after the other, and their length in bytes */
		inline const uint8_t *names() const	{ return m_names; }
		inline unsigned int bytes() const	{ return m_len; }

	private:
		void		request(uint64_t now);
		void		send();

		SkbPool *	m_pool;
		Aarp::Resolver *m_aarp;
		NetInfo *	m_info;
		uint8_t		m_mac[6];
		State		m_state;
		uint8_t		m_names[BYTES];
		unsigned int	m_len;
		unsigned int	m_count;

		/* Asking */
		uint16_t	m_tid;
		uint8_t		m_tries;
		uint64_t	m_next_us;
	};

} /* namespace At */

#endif /* __AT_ZONES_H */
