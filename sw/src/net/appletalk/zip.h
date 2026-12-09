#ifndef __AT_ZIP_H
#define __AT_ZIP_H

/*
 * ZIP, the zones. Its own packets (DDP type Ddp_Zip, socket Socket_Zip) start with a
 * function byte; GetNetInfo asks a router for an extended network's range, zone and
 * zone multicast address. The zone queries a Mac's Chooser makes (GetMyZone,
 * GetZoneList, GetLocalZones) go over ATP, with the function and an index in ATP's user
 * bytes, and the zone names in the response's data.
 */

#include <cstdint>

#include "tdl_endian.h"

namespace At {

	/* In ZIP's own packets */
	enum ZipFunction {
		Zip_Query		= 1,
		Zip_Reply		= 2,
		Zip_GetNetInfo		= 5,
		Zip_GetNetInfoReply	= 6,
		Zip_Notify		= 7,
		Zip_ExtReply		= 8,
	};

	/* In ATP's user bytes */
	enum ZipAtpFunction {
		Zip_GetMyZone		= 7,
		Zip_GetZoneList		= 8,
		Zip_GetLocalZones	= 9,
	};

	namespace Zip {

		/* GetNetInfo and its reply: this, then the zone name. The reply then has the
		 * zone's multicast address (a length byte, then the address), and the
		 * default zone's name if GNI_ZONE_INVALID is set.
		 */
		struct GetNetInfo {
			uint8_t		function;
			uint8_t		flags;		/* 0 in the request */
			Tdl::be16	start, end;	/* the network's range; 0 in the request */
		};
		static_assert(sizeof(GetNetInfo) == 6, "ZIP GetNetInfo");

		/* GetNetInfo Reply's flags */
		static const uint8_t GNI_ZONE_INVALID = 0x80;	/* not the asker's zone */
		static const uint8_t GNI_USE_BROADCAST = 0x40;	/* no zone multicast address */
		static const uint8_t GNI_ONLY_ONE_ZONE = 0x20;

		/* ATP's user bytes, in a zone query and in its response */
		struct AtpUser {
			uint8_t		function;	/* in the response: last, nonzero when the
							 * list ends there */
			uint8_t		zero;
			Tdl::be16	index;		/* the first zone wanted, from 1; in the
							 * response, how many zones it holds */
		};
		static_assert(sizeof(AtpUser) == 4, "ZIP's ATP user bytes");
	}

} /* namespace At */

#endif /* __AT_ZIP_H */
