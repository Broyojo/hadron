#!/usr/bin/env python3
"""A Windows Precision Touchpad on a USB cable that does not exist (findings #139).

Plays the device side of the usbredir protocol (SPICE's USB redirection, as QEMU's usb-redir
device speaks it): a full-speed USB HID device whose report descriptor is a Windows Precision
Touchpad (a touchpad collection with five contacts, scan time, contact count and a button; the
device-capabilities and certification-status feature reports; the configuration collection with
Input Mode and selective reporting). Windows binds it with its own drivers (usbhid, hidclass) and
runs its own precision-touchpad stack on it, so two-finger swipes become whatever Windows makes of
them: WM_MOUSEWHEEL, inertia, gestures. No guest driver, no test signing.

The descriptor follows the layout of the Magic Trackpad 2 descriptor in imbushuo's
mac-precision-touchpad (MIT), 16.00 by 11.49 cm with 7612 by 5065 logical units, and its default
certification blob, which Windows accepts from that driver.

KubeVirt (the VM needs spec.template.spec.domain.devices.clientPassthrough: {}):

    virtctl usbredir --no-launch <vm> -n <namespace>     # prints the local port to connect to
    usbredir-ptp.py 127.0.0.1:PORT [--control 47900] [--log FILE]

Then send commands, one per line, to the control port (nc 127.0.0.1 47900); each answers "ok"
when it has been played:

    swipe DY_MM [DURATION_MS] [HZ] [PROFILE] [DX_MM]
        Two fingers down at the pad's centre, 20 mm apart, move DY_MM millimetres (positive is
        towards the user, the fingers moving down the pad) over DURATION_MS (default 300) with a
        report every 1000/HZ ms (default 125 Hz), then lift. PROFILE is "linear" (constant speed,
        default), "ease" (smoothstep: slow start and stop, no fling) or "fling" (speeding up to
        the end, lifted at full speed, which is what starts inertia).
    hold MS          two fingers resting, not moving, for MS
    tap              one finger down and up (a click with tap-to-click)
    wait MS          nothing for MS
    state            Input Mode and switch states Windows has set
    quit             disconnect the device
"""
import argparse
import math
import socket
import struct
import sys
import threading
import time

# usbredir packet types and capabilities (usbredirproto.h)
HELLO, DEVICE_CONNECT, DEVICE_DISCONNECT, RESET, INTERFACE_INFO, EP_INFO = 0, 1, 2, 3, 4, 5
SET_CONFIGURATION, GET_CONFIGURATION, CONFIGURATION_STATUS = 6, 7, 8
SET_ALT_SETTING, GET_ALT_SETTING, ALT_SETTING_STATUS = 9, 10, 11
START_INTERRUPT_RECEIVING, STOP_INTERRUPT_RECEIVING, INTERRUPT_RECEIVING_STATUS = 15, 16, 17
CANCEL_DATA_PACKET, DEVICE_DISCONNECT_ACK = 21, 24
CONTROL_PACKET, BULK_PACKET, ISO_PACKET, INTERRUPT_PACKET = 100, 101, 102, 103
CAP_CONNECT_DEVICE_VERSION, CAP_DEVICE_DISCONNECT_ACK, CAP_EP_INFO_MAX_PACKET_SIZE = 1, 3, 4
CAP_64BITS_IDS, CAP_32BITS_BULK_LENGTH = 5, 6
# QEMU attaches a redirected device to an XHCI port only with the last three
OUR_CAPS = ((1 << CAP_CONNECT_DEVICE_VERSION) | (1 << CAP_DEVICE_DISCONNECT_ACK) | (1 << CAP_EP_INFO_MAX_PACKET_SIZE) |
            (1 << CAP_64BITS_IDS) | (1 << CAP_32BITS_BULK_LENGTH))
SUCCESS, STALL, INVAL = 0, 4, 2

REPORT_MT, REPORT_MODE, REPORT_FUNCSWITCH, REPORT_CAPS, REPORT_HQA = 0x05, 0x04, 0x06, 0x07, 0x08
CONTACTS = 5
X_MAX, Y_MAX = 7612, 5065          # logical units
X_MM, Y_MM = 160.0, 114.9          # physical size


def finger(reset_units):
    d = [0xA1, 0x02,                         # Collection (Logical)
         0x25, 0x01, 0x09, 0x47, 0x09, 0x42,  # Logical Max 1, Confidence, Tip Switch
         0x95, 0x02, 0x75, 0x01, 0x81, 0x02,  # 2 x 1 bit, Input (Data,Var,Abs)
         0x75, 0x01, 0x95, 0x06, 0x81, 0x03,  # 6 bits of padding
         0x95, 0x01, 0x75, 0x20, 0x27, 0xFF, 0xFF, 0xFF, 0xFF, 0x09, 0x51, 0x81, 0x02,  # Contact ID, 32 bits
         0x05, 0x01, 0x26, X_MAX & 0xFF, X_MAX >> 8, 0x75, 0x10,  # Generic Desktop, 16 bits
         0x55, 0x0E, 0x65, 0x11,              # Unit Exponent -2, Unit cm
         0x09, 0x30, 0x46, 0x40, 0x06, 0x95, 0x01, 0x81, 0x02,  # X, Physical Max 1600
         0x46, 0x7D, 0x04, 0x26, Y_MAX & 0xFF, Y_MAX >> 8, 0x09, 0x31, 0x81, 0x02]  # Y, Physical Max 1149
    if reset_units:
        d += [0x45, 0x00, 0x55, 0x00, 0x65, 0x00]
    return d + [0xC0]


def report_descriptor():
    d = [0x05, 0x0D, 0x09, 0x05, 0xA1, 0x01,  # Digitizer, Touch Pad, Collection (Application)
         0x85, REPORT_MT]
    for i in range(CONTACTS):
        if i:
            d += [0x05, 0x0D]
        d += [0x09, 0x22] + finger(i in (0, 1, 3))
    d += [0x05, 0x0D, 0x55, 0x0C, 0x66, 0x01, 0x10,  # Unit Exponent -4, Unit seconds
          0x47, 0xFF, 0xFF, 0x00, 0x00, 0x27, 0xFF, 0xFF, 0x00, 0x00,
          0x09, 0x56, 0x81, 0x02,              # Scan Time, 16 bits
          0x09, 0x54, 0x25, 0x7F, 0x75, 0x08, 0x81, 0x02,  # Contact Count, 8 bits
          0x05, 0x09, 0x09, 0x01, 0x25, 0x01, 0x75, 0x01, 0x81, 0x02,  # Button 1
          0x95, 0x07, 0x81, 0x03,              # 7 bits of padding
          0x05, 0x0D, 0x85, REPORT_CAPS,       # Device capabilities feature
          0x09, 0x55, 0x09, 0x59, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, 0x02, 0xB1, 0x02,
          0x06, 0x00, 0xFF, 0x85, REPORT_HQA,  # Certification status feature, 256 bytes
          0x09, 0xC5, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x96, 0x00, 0x01, 0xB1, 0x02,
          0xC0,
          0x05, 0x0D, 0x09, 0x0E, 0xA1, 0x01,  # Digitizer, Device Configuration
          0x85, REPORT_MODE, 0x09, 0x22, 0xA1, 0x02,
          0x09, 0x52, 0x15, 0x00, 0x25, 0x0A, 0x75, 0x08, 0x95, 0x01, 0xB1, 0x02,  # Input Mode
          0xC0,
          0xA1, 0x00, 0x85, REPORT_FUNCSWITCH,
          0x09, 0x57, 0x09, 0x58, 0x75, 0x01, 0x95, 0x02, 0x25, 0x01, 0xB1, 0x02,  # Surface, Button Switch
          0x95, 0x06, 0xB1, 0x03,
          0xC0,
          0xC0]
    return bytes(d)


HQA_BLOB = bytes.fromhex(
    "fc28fe8440cb9a870dbe573cb6700988" "07972d2be33834b66cedb0f7e59cf6c2" "2e841be8b45178431f284b7c2d53affc"
    "47701b596f7443c4f34718531aa2a171" "c7950e315521d3b51ee90cbaecb88919" "3eb3af75819d53b94157f46d3925297c"
    "87d9b498457da7269c653b856889d73b" "bdff1467f22bf02a4154f0fd2c667cf8" "c08f331303f1d3c10b89d91b62cd51b7"
    "80b8af3a10c18a5be88a56f08caafa35" "e942c4d855c338cc2b535c6952d5c873" "02387c73b641e7ff05d82b799ae23460"
    "8fa3321f097862bc80e30fbd65200813" "c1e2ee532d867ea75ac5d37d98be3148" "1ffbdaafa2a86a89d6bff2d3322a9ae4"
    "cf17b7b8f4e13308248bc443a5e524c2")
assert len(HQA_BLOB) == 256

REPORT_DESC = report_descriptor()
VID, PID = 0x1209, 0x0001          # pid.codes' test PID
DEVICE_DESC = struct.pack('<BBHBBBBHHHBBBB', 18, 1, 0x0200, 0, 0, 0, 64, VID, PID, 0x0100, 1, 2, 3, 1)
HID_DESC = struct.pack('<BBHBBBH', 9, 0x21, 0x0111, 0, 1, 0x22, len(REPORT_DESC))
CONFIG_DESC = (struct.pack('<BBHBBBBB', 9, 2, 9 + 9 + 9 + 7, 1, 1, 0, 0xA0, 50) +
               struct.pack('<BBBBBBBBB', 9, 4, 0, 0, 1, 3, 0, 0, 0) + HID_DESC +
               struct.pack('<BBBBHB', 7, 5, 0x81, 3, 64, 1))
STRINGS = {1: 'Hadron tests', 2: 'Hadron test precision touchpad', 3: '0001'}


class Device:
    def __init__(self, sock, log):
        self.sock, self.log = sock, log
        self.lock = threading.Lock()
        self.mode, self.surface, self.button = 0, 1, 1
        self.config = 0
        self.receiving = False
        self.next_id = 1 << 20
        self.scan = 0
        self.last_scan_time = time.monotonic()
        self.reports = 0
        self.connected = threading.Event()
        self.ids64 = False                # 64-bit ids once both hellos say so

    def say(self, *a):
        if self.log:
            print('%9.3f' % time.monotonic(), *a, file=self.log, flush=True)

    def send(self, type, header, data=b'', id=0):
        with self.lock:
            fmt = '<IIQ' if self.ids64 else '<III'
            self.sock.sendall(struct.pack(fmt, type, len(header) + len(data), id) + header + data)

    def recv_exact(self, n):
        buf = b''
        while len(buf) < n:
            chunk = self.sock.recv(n - len(buf))
            if not chunk:
                raise EOFError
            buf += chunk
        return buf

    def interface_and_eps(self):
        z = bytes(32)
        self.send(INTERFACE_INFO, struct.pack('<I', 1) + bytes([0]) + z[1:] + bytes([3]) + z[1:] + z + z)
        types, interval, iface = bytearray([255] * 32), bytearray(32), bytearray(32)
        mps = [0] * 32
        types[0] = types[16] = 0          # control, both directions
        mps[0] = mps[16] = 64
        types[17], interval[17], mps[17] = 3, 1, 64   # 0x81, interrupt
        self.send(EP_INFO, bytes(types) + bytes(interval) + bytes(iface) + struct.pack('<32H', *mps))

    def control(self, id, hdr, data):
        ep, req, rtype, status, value, index, length = struct.unpack('<BBBBHHH', hdr)
        out, st = b'', SUCCESS
        dtype, didx = value >> 8, value & 0xFF
        if rtype & 0x60 == 0:             # standard
            if req == 6:                  # GET_DESCRIPTOR
                if dtype == 1:
                    out = DEVICE_DESC
                elif dtype == 2:
                    out = CONFIG_DESC
                elif dtype == 3 and didx == 0:
                    out = bytes([4, 3, 0x09, 0x04])
                elif dtype == 3 and didx in STRINGS:
                    s = STRINGS[didx].encode('utf-16-le')
                    out = bytes([2 + len(s), 3]) + s
                elif dtype == 0x21:
                    out = HID_DESC
                elif dtype == 0x22:
                    out = REPORT_DESC
                else:
                    st = STALL
            elif req == 0:                # GET_STATUS
                out = b'\0\0'
            elif req in (1, 3, 11):       # CLEAR_FEATURE, SET_FEATURE, SET_INTERFACE
                pass
            elif req == 8:
                out = bytes([self.config])
            elif req == 9:
                self.config = value
            elif req == 10:
                out = b'\0'
            else:
                st = STALL
        elif rtype & 0x60 == 0x20:        # class (HID)
            rtyp, rid = dtype, didx
            if req == 1:                  # GET_REPORT
                if rtyp == 3 and rid == REPORT_CAPS:
                    out = bytes([REPORT_CAPS, CONTACTS, 0])     # five contacts, a click pad
                elif rtyp == 3 and rid == REPORT_HQA:
                    out = bytes([REPORT_HQA]) + HQA_BLOB
                elif rtyp == 3 and rid == REPORT_MODE:
                    out = bytes([REPORT_MODE, self.mode])
                elif rtyp == 3 and rid == REPORT_FUNCSWITCH:
                    out = bytes([REPORT_FUNCSWITCH, self.surface | self.button << 1])
                elif rtyp == 1 and rid == REPORT_MT:
                    out = self.frame([], False)
                else:
                    st = STALL
            elif req == 9:                # SET_REPORT
                if rtyp == 3 and rid == REPORT_MODE and len(data) >= 2:
                    self.mode = data[1]
                elif rtyp == 3 and rid == REPORT_FUNCSWITCH and len(data) >= 2:
                    self.surface, self.button = data[1] & 1, (data[1] >> 1) & 1
                else:
                    st = STALL
            elif req in (0x0A, 0x0B):     # SET_IDLE, SET_PROTOCOL
                pass
            elif req == 2:                # GET_IDLE
                out = b'\0'
            elif req == 3:                # GET_PROTOCOL
                out = b'\1'
            else:
                st = STALL
        else:
            st = STALL
        if rtype & 0x80:
            out = out[:length]
        self.say('control', 'type %#x req %#x value %#x index %d len %d ->' % (rtype, req, value, index, length),
                 'stall' if st else len(out) if rtype & 0x80 else 'ok', data.hex() if data else '')
        self.send(CONTROL_PACKET, struct.pack('<BBBBHHH', ep, req, rtype, st, value, index,
                                              len(out) if rtype & 0x80 else len(data)), out, id)

    def run(self):
        hello = b'hadron-usbredir-ptp 1'.ljust(64, b'\0') + struct.pack('<I', OUR_CAPS)
        self.send(HELLO, hello)
        while True:
            if self.ids64:
                type, length, id = struct.unpack('<IIQ', self.recv_exact(16))
            else:
                type, length, id = struct.unpack('<III', self.recv_exact(12))
            body = self.recv_exact(length) if length else b''
            if type == HELLO:
                self.ids64 = bool(struct.unpack('<I', body[64:68])[0] & (1 << CAP_64BITS_IDS))
                self.say('peer hello', body[:64].rstrip(b'\0').decode(), 'caps %#x' % struct.unpack('<I', body[64:68])[0])
                self.interface_and_eps()
                self.send(DEVICE_CONNECT, struct.pack('<BBBBHHH', 1, 0, 0, 0, VID, PID, 0x0100))
                self.connected.set()
            elif type == CONTROL_PACKET:
                self.control(id, body[:10], body[10:])
            elif type == SET_CONFIGURATION:
                self.config = body[0]
                self.say('set configuration', body[0])
                self.send(CONFIGURATION_STATUS, bytes([SUCCESS, self.config]), id=id)
                self.interface_and_eps()
            elif type == GET_CONFIGURATION:
                self.send(CONFIGURATION_STATUS, bytes([SUCCESS, self.config]), id=id)
            elif type == SET_ALT_SETTING:
                self.send(ALT_SETTING_STATUS, bytes([SUCCESS, body[0], body[1]]), id=id)
            elif type == GET_ALT_SETTING:
                self.send(ALT_SETTING_STATUS, bytes([SUCCESS, body[0], 0]), id=id)
            elif type == START_INTERRUPT_RECEIVING:
                self.receiving = True
                self.say('start interrupt receiving', hex(body[0]))
                self.send(INTERRUPT_RECEIVING_STATUS, bytes([SUCCESS, body[0]]), id=id)
            elif type == STOP_INTERRUPT_RECEIVING:
                self.receiving = False
                self.say('stop interrupt receiving', hex(body[0]))
                self.send(INTERRUPT_RECEIVING_STATUS, bytes([SUCCESS, body[0]]), id=id)
            elif type == RESET:
                self.say('reset')
                self.config = 0
            elif type == CANCEL_DATA_PACKET:
                pass
            elif type == DEVICE_DISCONNECT_ACK:
                return
            elif type == INTERRUPT_PACKET:   # an OUT interrupt transfer: none expected
                self.send(INTERRUPT_PACKET, struct.pack('<BBH', body[0], INVAL, 0), id=id)
            else:
                self.say('unhandled packet type', type, 'length', length)

    def frame(self, contacts, button):
        """contacts: list of (id, tip, x_mm, y_mm)."""
        now = time.monotonic()
        self.scan = (self.scan + int(round((now - self.last_scan_time) * 10000))) & 0xFFFF
        self.last_scan_time = now
        r = bytearray([REPORT_MT])
        for i in range(CONTACTS):
            if i < len(contacts):
                cid, tip, x, y = contacts[i]
                lx = max(0, min(X_MAX, int(round(x / X_MM * X_MAX))))
                ly = max(0, min(Y_MAX, int(round(y / Y_MM * Y_MAX))))
                r += struct.pack('<BIHH', 1 | (2 if tip else 0), cid, lx, ly)
            else:
                r += bytes(9)
        r += struct.pack('<HBB', self.scan, len(contacts), 1 if button else 0)
        return bytes(r)

    def report(self, contacts, button=False):
        r = self.frame(contacts, button)
        if self.receiving and self.surface:
            self.reports += 1
            self.next_id += 1
            self.send(INTERRUPT_PACKET, struct.pack('<BBH', 0x81, SUCCESS, len(r)), r, self.next_id)


def sleep_until(t):
    while True:
        d = t - time.monotonic()
        if d <= 0:
            return
        time.sleep(min(d, 0.002) if d > 0.003 else 0)


def swipe(dev, dy, duration=300.0, hz=125.0, profile='linear', dx=0.0, contact_base=[0]):
    cx, cy = X_MM / 2, Y_MM / 2 - dy / 2
    period = 1.0 / hz
    n = max(1, int(round(duration / 1000.0 * hz)))
    a, b = contact_base[0], contact_base[0] + 1
    contact_base[0] = (contact_base[0] + 2) % 250
    t0 = time.monotonic()

    def shape(f):
        if profile == 'ease':
            return f * f * (3 - 2 * f)
        if profile == 'fling':
            return f * f
        return f

    for i in range(n + 1):
        sleep_until(t0 + i * period)
        f = shape(i / n)
        x, y = cx + dx * f, cy + dy * f
        dev.report([(a, True, x - 10, y), (b, True, x + 10, y)])
    sleep_until(t0 + (n + 1) * period)
    x, y = cx + dx, cy + dy
    dev.report([(a, False, x - 10, y), (b, False, x + 10, y)])
    sleep_until(t0 + (n + 2) * period)
    dev.report([])


def hold(dev, ms, hz=125.0):
    period, t0 = 1.0 / hz, time.monotonic()
    n = int(ms / 1000.0 * hz)
    for i in range(n):
        sleep_until(t0 + i * period)
        dev.report([(200, True, X_MM / 2 - 10, Y_MM / 2), (201, True, X_MM / 2 + 10, Y_MM / 2)])
    sleep_until(t0 + n * period)
    dev.report([(200, False, X_MM / 2 - 10, Y_MM / 2), (201, False, X_MM / 2 + 10, Y_MM / 2)])
    time.sleep(period)
    dev.report([])


def control_server(dev, port):
    srv = socket.socket()
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(('127.0.0.1', port))
    srv.listen(1)
    while True:
        conn, _ = srv.accept()
        f = conn.makefile('rw')
        for line in f:
            words = line.split()
            if not words:
                continue
            try:
                cmd, args = words[0], words[1:]
                before = dev.reports
                if cmd == 'swipe':
                    swipe(dev, float(args[0]), *(float(a) for a in args[1:3]),
                          *(args[3:4]), *(float(a) for a in args[4:5]))
                elif cmd == 'hold':
                    hold(dev, float(args[0]))
                elif cmd == 'tap':
                    dev.report([(210, True, X_MM / 2, Y_MM / 2)])
                    time.sleep(0.05)
                    dev.report([(210, False, X_MM / 2, Y_MM / 2)])
                    time.sleep(0.008)
                    dev.report([])
                elif cmd == 'wait':
                    time.sleep(float(args[0]) / 1000)
                elif cmd == 'state':
                    pass
                elif cmd == 'quit':
                    f.write('ok\n')
                    f.flush()
                    dev.send(DEVICE_DISCONNECT, b'')
                    time.sleep(0.5)
                    dev.sock.close()
                    return
                else:
                    f.write('unknown command\n')
                    f.flush()
                    continue
                dev.say('command', line.strip(), 'reports', dev.reports - before)
                f.write('ok mode %d surface %d button %d receiving %d reports %d\n' %
                        (dev.mode, dev.surface, dev.button, dev.receiving, dev.reports - before))
            except Exception as e:  # noqa: BLE001 - report it to the controller and go on
                f.write('error %r\n' % e)
            f.flush()
        conn.close()


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('to', help='host:port of the usbredir socket (virtctl usbredir --no-launch)')
    p.add_argument('--control', type=int, default=47900, help='local control port (default 47900)')
    p.add_argument('--log', help='log every packet to this file')
    a = p.parse_args()
    host, port = a.to.rsplit(':', 1)
    log = open(a.log, 'a') if a.log else None
    sock = socket.create_connection((host, int(port)))
    sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    dev = Device(sock, log)
    threading.Thread(target=control_server, args=(dev, a.control), daemon=True).start()
    try:
        dev.run()
    except (EOFError, OSError) as e:
        dev.say('connection closed', e)


if __name__ == '__main__':
    sys.exit(main())
