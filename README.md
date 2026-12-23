# TalkBox #

USB / BlueTooth -> ADB and Wifi <-> LocalTalk for old Macs

![App Screenshot](./assets/front-pic.jpg)

*Note:* This is still a work in progress, see **Status** below

## Status ##

### Hardware ###

**Rev 0.8** - This is now the real thing (0.7 was the first prototype). Everything seems to work :-)

The main changes from the proto are:
- The board is smaller
- The Pico antenna sits on the edge of the board via a "notch" and I've keept copper away as much as I could which should improve the signal
- The Pico can be soldered directly onto the board using the castellations
- To ease the routing, I've changes a few pins but SW will detect the board revision and adjust accordingly

### Software ###

**Rev 0.6** - The code is still a bit rough but seems to work well:

  - The USB/BT <-> ADB bridge works well. I've been using it daily with little problems
  - The Wifi <-> LToUDP (LocalTalk over UDP) bridge seems fine. It does implement my LToUDP-U extension (see docs/) which so far nothing else does, to make LToUDP more usable on Wifi. I have PRs for Snow and minivmac in draft form.
  - The Wifi <-> Ethertalk bridge seems to work. It's the most fragile part in part because of issues out of our control, see below.
  - The USB of the Pico is used for debug/flashing or external power for now exclusively. It's messy, and the code behind it will be completely rewritten in favor of a nice console based menu system mirroring the screen & buttons. The reason is that I'm thinking of doing a "light" version without the screen (and possibly without localtalk). Right now the console has "magic" keys doing things (hint: p triggers the mac power button, r: some wifi info, arrows mimic the buttons etc...). This is all going to change soon.
  - The GUI could probably use some polishing
  - The reliability (or negative impact) of PIO-USB on core 0 when other things happen remains in need of testing. It can be interrupted by flash activity and it can interrupt core 0 for millisecond(s) which the full impact still needs to be determined. If it's a problem, we could look into making more use of irq based state machines, or moving it to core 1 at a lower priority level than ADB & LocalTalk interrupts, we'll see... For now I haven't seen any problem.

## Known issues ##

The main issue so far relate to the sharing of the radio between Wifi and Bluetooth, more explained below in the usage instructions

## AI Use note ##

I used AI during the development, to help with the HW routing, and to speed up the implementation and the HW validation. TinyDevLib is originally something I wrote ages ago, though it grew new features. I have been de-slopping it progressively and will continue to do so.

ADB is almost entirely rewritten and clean at this point, and is the most mature part. The low level LocalTalk is getting there. The rest of the networking is still a bit of a mess and the GUI could use some love.

## How to make ##

Pick up the JLCPCB files (Gerbers, BOM and CPL) and send them to ... JLCPCB :-)

You will need to procure and solder manually:
 - 1x Mini-DIN 8 female connector (Kycon KMDGX-8S-BS or equivalent)
 - 2x Mini-DIN 4 female connector (Kycon KMDGX-4S-BS or equivalent - S-Video connector basically)
 - 2x USB-A receptacles (Connfly DS1095-BNR0 or equivalent)
 - One of those little OLED + 4 buttons found on AliExpress (see photo), the board has standoff holes for the 0.96" and 1.3" variants (I prefer the latter), the pinout is on the PCB but they are all the same. The SW supports (and auto-detects) SSD1306 (or compatible like SSD1315) and SH1106 (or compatible). You will need to elevate the display sufficiently to clear the USB connectors.
 - A Raspberry Pi Pico 2W (with or without pins)
 - [Optional] Pin headers for the various headers (debug UART is currently unused, so are the LEDs headers etc.. so you really don't actually need any of them at the moment)
 
I have no plan to sell them myself, but feel free to, I don't mind. A case would be a welcome contribution as well :-)

## How to use ##

Plug it into the ADB port of the Mac. It will get its power from there or from the Pico micro-USB (plugging both shouldn't hurt).

The power consumption is reasonably low (minus what you put on USB and gets higher if you use Wifi) but so far the 500mA available of most macs gives plenty of margin. You might want to avoid RGB USB keyboards though :-) There's a built-in power consumption monitor (look at the Info menu on the OLED screen).

If you believe you need more power, you can power it from the Pico OTG micro-USB. It will use power from whatever provides the highest voltage via diodes, and for USB a proper USB power switch is there as well. I didn't think necessary to use an explicit jumper for that, but let me know if you beg to differ for a future revision.

### ADB ###

So ADB should just come up. USB + ADB should "just work" (famous last words). Use the screen and buttons to enable Bluetooth and pair BT keyboards and mice if you want, and hopefully they just work too. *Sometimes* they can take a while to re-pair at powerup, possibly due to the issues between Bluetooth and Wifi described below.

**Important**: ADB is NOT hotplug, and the Mac can get really confused if ADB things come and go after boot. It's also not electrically protected for hotplug. There are tools Mac side that can trigger an ADB reset but generally it's not recommended. So if you do things like reboot the box while the Mac is up, the emualted keyboards/mouse might end up colliding with real ones you have on the same bus, or the mouse might switch to lower resolution, etc... the fix is to reboot the Mac. Better to only plug/unplug ADB (including the ADB through connector on Talkbox) when the power is off.

### LocalTalk ###

Things can get more complicated with Localtalk. First turn Wifi On and configure it in the Wifi menu. Then use the Localtalk menu to choose whether you want LocalTalk to operate as a LToUDP bridge or an Ethertalk bridge.

*Note:** Wifi is currently DHCP only. This will be fixed in a future SW version.

#### LToUDP bridge ####

The bridge encapsulates (and decapsulates) LocalTalk frames into UDP packets, multicast by default, as implemented by a bunch of emulators today. It does support my proposed extension LToUDP-U that allows peers who recognize each other to switch to Unicast, which should significantly improve usability over Wifi when interacting with another device or emulator that supports that extension.

#### EtherTalk bridge ###

The Ethertalk bridge presents itself as a router to the Mac (but not to the outside world) and acts as an AppleTalk NAT bridge.

It turns the LocalTalk frames into Ethertalk frames on the wifi and vice-versa.

Due to LocalTalk strong timing requirements in term of discovery etc... the Appletalk addresses get NATed accross. The bridge will let the Mac acquire a node number independently, without giving it a network number. Then as it discovers the network topology wifi side, it picks a network number for the Mac (cable) side at random that doesn't conflit with anything wifi side, and sends it over, establishing itself as a router from the Mac point of view. The mac then "detects" the talkbox as a router, and talkbox NATs between the two sides. A few nits to keep in mind:

  * AFP is clamped at AFP 2.1 on purpose. There's a bug in MacOS AppleShare client that will crash with AFP 2.2 servers over AppleTalk if they don't provide an icon and netatalk doesn't seem to (At least for me), so boom ! It also filters out IP addresses from the list sent by the server as they tend to cause my macs to try to connect via IP and fail (over localtalk, we don't do MacIP .. .yet). A future SW version will make this clamp configurable, especially since Netatalk has a workaround that can be enabled (by sending an icon).
  * Some Wifi access points incorrectly mess up AARP frames (translating them to Ethernet II which the target won't always recognise). There's a bug in Linux mac80211 stack for which I sent a patch upstream, but it won't hit the world for a while. This is mitigated (at least with some access points) by disabling 802.11n aggregation, so I put an option for that in the menus and set it to disable aggregation by default.
  * If you turn wifi or the bridge off/on you probably should also turn the Mac Appletalk off, then back on. The Mac will acquire an address by testing for collisions, and will not accept a new network number on a live appletalk. So if the box gets rebooted or the bridge restarted, it might acquire new ones and the mac gets confused.
  * Similarly to above, if the wifi comes back too slowly at power on, it's possible that things won't work until you turn AppleTalk off and back On on the Mac. I'm trying to solve these issues but it can still happen.

### Wifi & Bluetooth issues ###

I mentioned earlier known issues related to Bluetooth, Wifi and the shared radio:

The Pico Wifi/BT chip is not the best :-) It has a tiny little antenna on the PCB that has poor signal quality (which is not helped by the big PCB around it, though HW 0.8 has improved that a bit from the 0.7 prototype), but more importantly, it shares a single 2.4Ghz radio between Bluetooth and Wifi on some kind of "time slice" mechanism. When the Radio is doing BT it's not listening to Wifi and vice-versa.

The end result is that they walk on each other toes, and *usually* bluetooth wins causing wifi packet loss, which AppleTalk isn't fan of.

I have tuned things to what I think is a reasonable balance of shared time on the radio, it seems to work ok, but there are a few things worth knowing:
 - Turning Wifi off will give full bandwidth to BT. That will make BT mice smoother
 - There's a setting in the Wifi config to "favor Wifi". Use it if you have problems, it will give more bandwidht to Wifi, at the expense of more "choppy" mouse movements when using a BT mouse.
 - When the device boots up, all the BT devices try connecting and Wifi tries to connect to the AP all at the same time. That's usually when things go wrong. Occasionally the Wifi connections stalls. It should eventually retry but that's currently taking too long. I plan to improve that further by retrying more quickly (including sending DHCP packets more quickly). Using a fixed IP (when I add support for that) can help. Similarly, occasionally a BT device will fail to reconnect right away (it will eventually succeed, but that's rare.

That's it for today, a better guide is needed for sure. Have fun !

### Incomplete TODO list ###
 - Rewrite the USB-console side UI
 - Add fixed TCP/IP configuration in addition to DHCP
 - More de-slopping of the code
 - Add BT/USB joysticks/paddles support (simulate ADB Gravis etc...)
 - Add tunables for some ADB things, look at Intl keyboards, mouse speed, etc...)
 - Web UI/TCP API for remote configuration ?
 - In-band (ADB based) config UI ?
 - Make I2C async so screen refresh don't hog network frames
 - Firmwmare update via USB sticks
 - Investigate doing a "light" version (no display ? No localtalk ? ...)
 - Should we add (or replace) the screen option with one of the AliExpress with a rotary encoder ?
 - Test test test
 - MacIP ?
 - ....


Ah yes, licenses: The code is MIT, and the HW is CERN Open Hardware Licence Version 2.

## Thanks ##

Thanks heaps to Matt Evans for reviewing my early schematics and coming with a few ideas of improvements

