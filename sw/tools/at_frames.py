#!/usr/bin/env python3
"""
Exchange EtherTalk Phase 2 frames (802.3, SNAP AARP or DDP) with a TalkBox
whose AppleTalk check is on ('a' on its console, src/net/at_probe.h), from a
Linux PC on the same network. It needs a raw socket: run it as root, or give
python CAP_NET_RAW.

It prints every AppleTalk frame it hears. With --answer, it answers each AARP
probe it hears with an AARP response, as if it held the probed address: the
TalkBox should print "is taken", which shows that a frame sent to its own MAC
reached it. With --broadcast, it sends an AARP request to the AppleTalk
broadcast every second, for an address nobody holds: the TalkBox should print
each one, which shows that the broadcast address passes its filter.

    sudo at_frames.py wlp12s0                       # listen
    sudo at_frames.py wlp12s0 --answer --broadcast  # and talk back
"""
import argparse
import select
import socket
import struct
import sys
import time

AT_BROADCAST = bytes.fromhex("090007ffffff")
SNAP_DDP = bytes.fromhex("080007809b")
SNAP_AARP = bytes.fromhex("00000080f3")
LLC = bytes.fromhex("aaaa03")

ETH_P_802_2 = 0x0004		# every 802.3 frame with an LLC header
SOL_PACKET = 263
PACKET_ADD_MEMBERSHIP = 1
PACKET_MR_MULTICAST = 0

AARP_NAMES = {1: "request", 2: "response", 3: "probe"}

# The address the broadcast requests ask for: in the startup range, and no
# TalkBox probes node 254
ASK_NET, ASK_NODE = 0xfffe, 254


def mac_str(m):
	return ":".join("%02x" % b for b in m)


def open_socket(iface):
	s = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(ETH_P_802_2))
	s.bind((iface, 0))
	ifindex = socket.if_nametoindex(iface)
	mreq = struct.pack("iHH8s", ifindex, PACKET_MR_MULTICAST, 6, AT_BROADCAST)
	s.setsockopt(SOL_PACKET, PACKET_ADD_MEMBERSHIP, mreq)
	return s


def frame(dst, src, snap, payload):
	f = dst + src + struct.pack("!H", 8 + len(payload)) + LLC + snap + payload
	return f.ljust(60, b"\0")


def aarp(function, sha, spa, tha, tpa):
	return struct.pack("!HHBBH", 1, 0x809b, 6, 4, function) + \
		sha + struct.pack("!xHB", *spa) + tha + struct.pack("!xHB", *tpa)


def show(f, mine):
	dst, src = f[0:6], f[6:12]
	length = struct.unpack("!H", f[12:14])[0]
	body = f[22:14 + length]
	who = "us" if src == mine else mac_str(src)
	if f[17:22] == SNAP_AARP:
		if len(body) < 28:
			print("AARP, short, from %s" % who)
			return None
		fn = struct.unpack("!H", body[6:8])[0]
		spa = struct.unpack("!xHB", body[14:18])
		tpa = struct.unpack("!xHB", body[24:28])
		print("AARP %s: %u.%u (%s) for %u.%u, to %s, from %s" %
		      (AARP_NAMES.get(fn, "?"), spa[0], spa[1], mac_str(body[8:14]), tpa[0], tpa[1],
		       mac_str(dst), who))
		return fn, src, tpa
	if len(body) < 13:
		print("DDP, short, from %s" % who)
		return None
	dnet, snet, dnode, snode, dsock, ssock, typ = struct.unpack("!xxxxHHBBBBB", body[:13])
	print("DDP %u.%u:%u -> %u.%u:%u type %u, %u bytes, to %s, from %s" %
	      (snet, snode, ssock, dnet, dnode, dsock, typ, len(body) - 13, mac_str(dst), who))
	return None


def main():
	p = argparse.ArgumentParser(description=__doc__,
				    formatter_class=argparse.RawDescriptionHelpFormatter)
	p.add_argument("iface", help="the interface on the TalkBox's network, e.g. wlp12s0")
	p.add_argument("--answer", action="store_true", help="answer AARP probes as their holder")
	p.add_argument("--broadcast", action="store_true",
		       help="send an AARP request to the AppleTalk broadcast every second")
	args = p.parse_args()

	s = open_socket(args.iface)
	mine = bytes.fromhex(open("/sys/class/net/%s/address" % args.iface).read().strip()
			     .replace(":", ""))
	print("listening on %s (%s)%s%s" % (args.iface, mac_str(mine),
					    ", answering probes" if args.answer else "",
					    ", broadcasting requests" if args.broadcast else ""))
	sent = answered = 0
	next_bcast = time.monotonic()
	try:
		while True:
			now = time.monotonic()
			if args.broadcast and now >= next_bcast:
				s.send(frame(AT_BROADCAST, mine, SNAP_AARP,
					     aarp(1, mine, (ASK_NET, 253), bytes(6), (ASK_NET, ASK_NODE))))
				sent += 1
				print("sent AARP request %u for %u.%u, to the broadcast" %
				      (sent, ASK_NET, ASK_NODE))
				next_bcast = now + 1
			r, _, _ = select.select([s], [], [], 0.1)
			if not r:
				continue
			f = s.recv(2048)
			if len(f) < 22 or f[14:17] != LLC or f[17:22] not in (SNAP_AARP, SNAP_DDP):
				continue
			got = show(f, mine)
			if not (args.answer and got and got[0] == 3 and got[1] != mine):
				continue
			fn, prober, addr = got
			s.send(frame(prober, mine, SNAP_AARP, aarp(2, mine, addr, prober, addr)))
			answered += 1
			print("sent AARP response for %u.%u, to %s" % (addr[0], addr[1], mac_str(prober)))
	except KeyboardInterrupt:
		print("\n%u requests sent, %u probes answered" % (sent, answered))


if __name__ == "__main__":
	sys.exit(main())
