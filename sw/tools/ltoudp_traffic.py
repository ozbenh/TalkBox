#!/usr/bin/env python3
"""
Send LToUDP frames to the LToUDP multicast group, 239.192.76.84 port 1954,
to give a TalkBox in LToUDP mode some traffic to pass to its cable: the
simulator's main screen then blinks its activity arrows, and the LocalTalk
page's "in" count goes up. The simulator's bridge uses the host's sockets,
and the group's datagrams loop back to the host, so run it on the same
machine as the simulator. It works on a real TalkBox on the same network
too, but then the frames reach the Macs on its cable.

Each frame goes to the LocalTalk broadcast (node 255) from node --node: a
short DDP datagram to the NBP socket (2) with a few bytes of padding, which
no Mac takes for a real lookup. Frames go in bursts of --burst, one every
--interval seconds within a burst, with --pause seconds between bursts, so
the arrows both blink and stop.

    ltoudp_traffic.py                       # bursts of 20, forever
    ltoudp_traffic.py --burst 1 --pause 2   # one lone frame every 2 s
"""
import argparse
import os
import socket
import struct
import time

GROUP = "239.192.76.84"
PORT = 1954

LLAP_BROADCAST = 0xFF
LLAP_DDP_SHORT = 0x01


def frame(sender_id, node, n):
    """Return an LToUDP datagram: the sender ID, the LLAP header, a short
    DDP header (length, destination and source sockets, type) and n's low
    byte as padding."""
    payload = bytes([n & 0xFF, 0, 0, 0])
    ddp = struct.pack(">HBBB", 5 + len(payload), 2, 0xFD, 0x7F) + payload
    llap = bytes([LLAP_BROADCAST, node, LLAP_DDP_SHORT])
    return sender_id + llap + ddp


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--node", type=int, default=200,
                    help="the LocalTalk node the frames come from (default 200)")
    ap.add_argument("--burst", type=int, default=20,
                    help="frames in a burst (default 20)")
    ap.add_argument("--interval", type=float, default=0.1,
                    help="seconds between the frames of a burst (default 0.1)")
    ap.add_argument("--pause", type=float, default=3.0,
                    help="seconds between bursts (default 3)")
    ap.add_argument("--count", type=int, default=0,
                    help="stop after this many bursts (default 0: never)")
    args = ap.parse_args()

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP)
    sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 1)
    sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_LOOP, 1)
    sender_id = os.urandom(4)

    bursts = 0
    sent = 0
    try:
        while not args.count or bursts < args.count:
            for i in range(args.burst):
                sock.sendto(frame(sender_id, args.node, sent), (GROUP, PORT))
                sent += 1
                if i + 1 < args.burst:
                    time.sleep(args.interval)
            bursts += 1
            print("burst %d: %d frames sent in all" % (bursts, sent), flush=True)
            if not args.count or bursts < args.count:
                time.sleep(args.pause)
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
