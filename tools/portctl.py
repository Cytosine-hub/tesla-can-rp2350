#!/usr/bin/env python3
"""Inspect/control RP2350's binary USB CDC endpoint from macOS/Linux."""
import argparse
import json
import time
from dashboard import SerialBackend

LINK_ERROR_COUNTERS = (
    'uart_malformed', 'uart_crc_errors', 'uart_overflow', 'uart_framing_errors',
    'uart_parity_errors', 'uart_breaks', 'uart_overruns',
    'usb_malformed', 'usb_crc_errors', 'usb_overflow',
)


def verify_link(backend, pause=time.sleep):
    """Read link and firmware status on an offline bench over RP2350 USB."""
    boot_id = backend.status()['boot_id']
    statuses = []
    readings = []
    for sample in range(4):
        if sample:
            pause(1)
        code, diagnostic = backend.diagnostics()
        status = backend.status()
        if status['boot_id'] != boot_id:
            return dict(ok=False, error='rp2350_restarted')
        if code != 200:
            return dict(ok=False, error='diagnostics_unavailable', detail=diagnostic)
        if not status['linked']:
            return dict(ok=False, error='rp2350_offline')
        readings.append(diagnostic)
        statuses.append(status)

    counters = ('uart_rx_bytes', 'uart_good', *LINK_ERROR_COUNTERS)
    intervals = [
        {key: current[key] - previous[key] for key in counters}
        for previous, current in zip(readings, readings[1:])
    ]
    if any(value < 0 for delta in intervals for value in delta.values()):
        return dict(ok=False, error='link_counters_reset_or_wrapped')
    delta = {key: sum(interval[key] for interval in intervals) for key in counters}
    tx_delta = [current['tx'] - first['tx'] for first, current in
                zip(statuses[0]['buses'], statuses[-1]['buses'])]
    passive_can = all(
        bus['mode'] in (0, 1) and bus['epoch'] == first['epoch'] and bus['tx'] == first['tx']
        for status in statuses for first, bus in zip(statuses[0]['buses'], status['buses'])
    )
    checks = dict(
        continuous_uart=all(interval['uart_good'] > 0 for interval in intervals),
        no_new_link_errors=not any(delta[key] for key in LINK_ERROR_COUNTERS)
        and statuses[0]['c3_link_errors'] == statuses[-1]['c3_link_errors'],
        passive_can=passive_can,
    )

    business = backend.business()
    advanced = backend.advanced()
    capabilities = dict(
        business_preview=business.get('linked', False),
        advanced_preview=advanced.get('linked', False),
        research_status=backend.research()[0] == 200,
        telemetry=backend.telemetry()[0] == 200,
        maintenance_status=backend.system()[0] == 200,
    )
    status = backend.status()
    if status['boot_id'] != boot_id:
        return dict(ok=False, error='rp2350_restarted')
    if not status['linked']:
        return dict(ok=False, error='rp2350_offline')
    return dict(ok=all(checks.values()), boot_id=boot_id, samples=len(readings), checks=checks,
                link_counter_delta=delta, can_tx_delta=tx_delta, firmware_readers=capabilities)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port', required=True, help='/dev/cu.usbmodem... (RP2350, not USB-CAN)')
    parser.add_argument('operation', choices=['status', 'watch', 'diagnostics', 'verify', 'features', 'business', 'silent-lock-on', 'silent-lock-off', 'silent', 'disable', 'bench', 'test', 'capture-on', 'capture-off', 'bitrate', 'profile'])
    parser.add_argument('--bus', type=int, default=0); parser.add_argument('--value', type=int)
    args = parser.parse_args(); backend = SerialBackend(args.port)
    try:
        deadline = time.monotonic() + 3
        while not backend.status()['linked'] and time.monotonic() < deadline: time.sleep(.05)
        if not backend.status()['linked']: raise SystemExit('No valid RP2350 status received in 3 seconds')
        if args.operation == 'watch':
            while True: print(json.dumps(backend.status(), ensure_ascii=False)); time.sleep(.5)
        if args.operation == 'status': print(json.dumps(backend.status(), indent=2, ensure_ascii=False)); return
        if args.operation == 'business':
            state=backend.business();print(json.dumps(state,indent=2,ensure_ascii=False))
            if not state.get('linked'):raise SystemExit(1)
            return
        if args.operation == 'features':
            features=backend.features();print(json.dumps(features,indent=2,ensure_ascii=False))
            if not features.get('linked'):raise SystemExit(1)
            return
        if args.operation == 'diagnostics':
            code, result = backend.diagnostics()
            if code != 200: raise SystemExit('Diagnostics unavailable: ' + json.dumps(result))
            print(json.dumps(result, indent=2, ensure_ascii=False)); return
        if args.operation == 'verify':
            report = verify_link(backend)
            print(json.dumps(report, indent=2, ensure_ascii=False))
            if not report['ok']: raise SystemExit(1)
            return
        if args.operation in ('silent-lock-on','silent-lock-off'):
            code, result = backend.system(op=14, argument=int(args.operation=='silent-lock-on'), boot=backend.status()['boot_id'])
            print(json.dumps(result, indent=2, ensure_ascii=False))
            if code != 200: raise SystemExit(1)
            return
        mapping = {'silent': (2, 1), 'disable': (2, 0), 'bench': (2, 2), 'test': (5, 0),
                   'capture-on': (4, 1), 'capture-off': (4, 0), 'bitrate': (3, args.value), 'profile': (6, args.value)}
        op, value = mapping[args.operation]
        if value is None: parser.error('--value is required for bitrate/profile')
        code, result = backend.transact(op, args.bus, value)
        print(json.dumps(result));
        if code != 200: raise SystemExit(1)
    except KeyboardInterrupt: pass
    finally: backend.close()

if __name__ == '__main__': main()
