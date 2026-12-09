#ifndef __AT_AFP_H
#define __AT_AFP_H

/*
 * ASP and AFP, the file server's protocols over ATP, as far as the NAT reads them.
 *
 * A Mac asks a server for its info with an ASP GetStatus, an ATP request with the function
 * in its first user byte. The answer's data is AFP's server info: offsets to its parts,
 * flags, the server's name, and the AFP versions the server speaks. Since AFP 2.2, a
 * server also lists the addresses it answers on, AppleTalk's and IP's. A Mac whose client
 * sees an IP address there can try AFP over TCP first, and a Mac on LocalTalk can't reach
 * it, so the client waits for the attempt to time out.
 *
 * AppleShare Client 3.7.4 has a bug in AFP 2.2 sessions: after it opens a volume, it
 * builds its next request through a register that holds the server icon's place in the
 * info. That register is 0 when the server sends no icon, and the Mac crashes. Over TCP
 * the register holds a valid pointer, which hides the bug. Netatalk 2.4.9 doesn't list
 * AFP 2.2 over AppleTalk.
 */

#include <cstdint>

namespace At {

	/* ASP's functions, in the first user byte of a request */
	enum AspFunction {
		Asp_CloseSess		= 1,
		Asp_Command		= 2,
		Asp_GetStatus		= 3,
		Asp_OpenSess		= 4,
		Asp_Tickle		= 5,
		Asp_Write		= 6,
		Asp_WriteContinue	= 7,
		Asp_Attention		= 8,
	};

	namespace Afp {

		/*
		 * Remove every address but AppleTalk's from the address list of the server
		 * info from p to end, and return how many it removed. The parts after the
		 * list keep their places: the AppleTalk addresses move to the list's front,
		 * and its count shrinks. Return 0, and change nothing, for info without a
		 * list or with a list that doesn't fit.
		 */
		unsigned int	remove_ip_addrs(uint8_t *p, const uint8_t *end);

		/*
		 * Keep only the versions up to AFP 2.1 in the server info from p to end,
		 * and return how many it removed. The parts after the list keep their
		 * places, as with remove_ip_addrs(). Return 0, and change nothing, for a
		 * list that doesn't fit.
		 */
		unsigned int	trim_versions(uint8_t *p, const uint8_t *end);
	}

} /* namespace At */

#endif /* __AT_AFP_H */
