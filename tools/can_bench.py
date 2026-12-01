#!/usr/bin/env python3
"""Independent USB-CAN test peer; receive by default, synthetic TX only on request."""
import argparse
import time

def main():
    import can
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--interface', choices=['gs_usb', 'slcan', 'socketcan'], default='gs_usb')
    parser.add_argument('--channel', default='0', help='gs_usb index, /dev/cu... for slcan, or can0')
    parser.add_argument('--bitrate', type=int, choices=[125000, 250000, 500000, 1000000], default=500000)
    parser.add_argument('--send-test', action='store_true', help='send synthetic 0x710 frames on an isolated bench')
    args = parser.parse_args()
    channel = int(args.channel) if args.interface == 'gs_usb' and args.channel.isdigit() else args.channel
    with can.Bus(interface=args.interface, channel=channel, bitrate=args.bitrate) as bus:
        counter, sent_at = 0, 0.
        print('USB-CAN peer started; Ctrl-C to stop', flush=True)
        try:
            while True:
                now = time.monotonic()
                if args.send_test and now - sent_at >= .5:
                    data = b'TEST' + counter.to_bytes(4, 'little')
                    bus.send(can.Message(arbitration_id=0x710, data=data, is_extended_id=False))
                    counter = (counter + 1) & 0xffffffff; sent_at = now
                message = bus.recv(timeout=.05)
                if message is not None: print(message, flush=True)
        except KeyboardInterrupt: pass

if __name__ == '__main__': main()
