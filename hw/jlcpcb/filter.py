#!/usr/bin/env python3
# Turn Konnect's JLCPCB export into the order files in this folder.
#
# Usage: filter.py EXPORT_DIR
#
# Reads EXPORT_DIR/BOM-talkbox.csv and CPL-talkbox.csv, keeps only the parts JLCPCB
# assembles, adds the rotation offsets of cpl-corrections.csv to the CPL, and writes the
# two files here. Gerbers are copied by hand (see README.md).
import csv
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))

# Through-hole parts, bought separately and fitted by hand.
HAND_FITTED = {'J1', 'J2', 'J3', 'J4', 'J6', 'J8', 'J9', 'J14', 'U1'}

def main(src):
    with open(os.path.join(HERE, 'cpl-corrections.csv')) as f:
        offset = {row['Footprint']: float(row['Offset']) for row in csv.DictReader(f)}

    # BOM: drop the hand-fitted parts, and the lines left empty by that.
    footprint = {}
    with open(os.path.join(src, 'BOM-talkbox.csv')) as f, \
         open(os.path.join(HERE, 'BOM-talkbox.csv'), 'w', newline='') as out:
        rows = csv.reader(f)
        w = csv.writer(out, quoting=csv.QUOTE_ALL)
        w.writerow(next(rows))
        for comment, refs, fp, lcsc in rows:
            kept = [r for r in refs.split(',') if r not in HAND_FITTED]
            for r in kept:
                footprint[r] = fp.split(':')[-1]
            if kept:
                w.writerow([comment, ','.join(kept), fp, lcsc])

    # CPL: keep the BOM's parts (this drops holes and fiducials too), add the offsets.
    with open(os.path.join(src, 'CPL-talkbox.csv')) as f, \
         open(os.path.join(HERE, 'CPL-talkbox.csv'), 'w', newline='') as out:
        rows = csv.reader(f)
        w = csv.writer(out)
        w.writerow(next(rows))
        placed = 0
        for ref, x, y, layer, rot in rows:
            if ref not in footprint:
                continue
            w.writerow([ref, x, y, layer,
                        '%.6f' % ((float(rot) + offset.get(footprint[ref], 0)) % 360)])
            placed += 1

    print('%d parts in the BOM, %d in the CPL' % (len(footprint), placed))
    if placed != len(footprint):
        sys.exit('BOM and CPL disagree')

if __name__ == '__main__':
    main(sys.argv[1])
