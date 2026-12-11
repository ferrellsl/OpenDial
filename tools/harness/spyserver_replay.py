#!/usr/bin/env python3
"""spyserver_replay.py - a stand-in SpyServer that plays a .cu8 recording (2.1, harness only).

    python spyserver_replay.py file.cu8 [port] [--device hf|rtl|airspy] [--no-control] [--loop]

It speaks the parts of the SpyServer protocol that iqsource_spy.hpp uses: it waits for HELLO,
sends DEVICE_INFO and CLIENT_SYNC like the real server for that receiver, takes SET_SETTING
commands (logging each), and once STREAMING_ENABLED = 1 sends INT16 IQ messages in real time
at the rate the client chose (the receiver's full rate halved DECIMATION times).

The recording is a 1,488,375 S/s .cu8 (what `nrsc5 -w` writes); it is resampled with scipy to
that rate first - so the client's resampler has to undo exactly this, and a test can compare.
  --device hf      Airspy HF+: 768,000 S/s full rate (the client must resample UP)
  --device rtl     RTL-SDR at 2,400,000 S/s (down, by 2.4M -> 1.488M)
  --device airspy  Airspy Mini: 6,000,000 S/s; the client should take 1,500,000 (halved twice)
  --no-control     CLIENT_SYNC says "can't control" (another client is first)
  --level X        the signal's peak as a share of full scale (default 0.49); a real receiver
                   keeps headroom, so its wanted signal sits well below 16-bit full scale
  --impulse S      every S seconds, a 30 us burst at full scale (impulse noise, a strong
                   neighbor keying up): what made OpenDial's level jump and HD drop (2.1 test 1)
Needs numpy and scipy. One client, then it exits.
"""
import socket, struct, sys, threading, time
import numpy as np
from scipy.signal import resample_poly
from math import gcd

args = sys.argv[1:]
def flag(name):
    if name in args: args.remove(name); return True
    return False
def opt(name, default):
    if name in args:
        i = args.index(name); v = args[i + 1]; del args[i:i + 2]; return v
    return default
device = opt('--device', 'hf')
control = not flag('--no-control')
loop = flag('--loop')
level = float(opt('--level', '0.49'))
impulse = float(opt('--impulse', '0'))
path = args[0]
port = int(args[1]) if len(args) > 1 else 5555

IN_RATE = 1488375
#            type, max rate, decimation stages, max gain index, min freq, max freq, min decimation
DEVICES = {'hf':     (2, 768000, 8, 8, 9000, 260000000, 0),
           'rtl':    (3, 2400000, 6, 28, 24000000, 1766000000, 0),
           'airspy': (1, 6000000, 9, 21, 24000000, 1800000000, 0)}
dtype, max_rate, stages, max_gain, fmin, fmax, min_dec = DEVICES[device]

PROTOCOL_ID = (2 << 24) | (0 << 16) | 1700
def msg(mtype, body, seq=[0]):
    seq[0] += 1
    return struct.pack('<5I', PROTOCOL_ID, mtype, 0, seq[0], len(body)) + body

def recv_exact(c, n):
    b = b''
    while len(b) < n:
        part = c.recv(n - len(b))
        if not part: raise EOFError
        b += part
    return b

state = {'freq': 0, 'dec': 0, 'fmt': 0, 'mode': 0, 'gain': 0, 'dgain': 0, 'on': False}
NAMES = {0: 'STREAMING_MODE', 1: 'STREAMING_ENABLED', 2: 'GAIN', 100: 'IQ_FORMAT', 101: 'IQ_FREQUENCY',
         102: 'IQ_DECIMATION', 103: 'IQ_DIGITAL_GAIN'}
KEYS = {0: 'mode', 1: 'on', 2: 'gain', 100: 'fmt', 101: 'freq', 102: 'dec', 103: 'dgain'}
started = threading.Event()

def reader(c):
    try:
        while True:
            cmd, size = struct.unpack('<2I', recv_exact(c, 8))
            body = recv_exact(c, size) if size else b''
            if cmd == 0:
                ver = struct.unpack('<I', body[:4])[0]
                print(f'HELLO version {ver >> 24}.{(ver >> 16) & 255}.{ver & 65535} from "{body[4:].decode(errors="replace")}"', flush=True)
                c.sendall(msg(0, struct.pack('<12I', dtype, 0x1234ABCD, max_rate, max_rate, stages, 1, max_gain,
                                             fmin, fmax, 16, min_dec, 0)))
                c.sendall(msg(1, struct.pack('<9I', 1 if control else 0, min(10, max_gain - 1), 100000000, 100000000, 100000000,
                                             fmin, fmax, fmin, fmax)))
            elif cmd == 2:
                setting, value = struct.unpack('<2I', body[:8])
                print(f'SET {NAMES.get(setting, setting)} = {value}', flush=True)
                if setting in KEYS: state[KEYS[setting]] = value
                if setting == 1 and value == 1: started.set()
            else:
                print(f'command {cmd} ({size} bytes)', flush=True)
    except (EOFError, OSError):
        print('client gone', flush=True)
        started.set()

raw = np.fromfile(path, dtype=np.uint8).astype(np.float32)
iq = ((raw[0::2] - 127.5) + 1j * (raw[1::2] - 127.5)) / 128.0

def resampled(dec):
    rate = max_rate >> dec
    g = gcd(rate, IN_RATE)
    t0 = time.time()
    out = resample_poly(iq, rate // g, IN_RATE // g).astype(np.complex64)
    print(f'resampled to {rate} S/s ({rate // g}/{IN_RATE // g}) in {time.time() - t0:.1f} s', flush=True)
    return out
# Resample ahead for the halving the client should pick (the smallest rate >= 1,488,375, else the
# fastest), like a real server it must then start at once; anything else is done when asked.
expect = max([d for d in range(min_dec, stages + 1) if (max_rate >> d) >= IN_RATE] or [min_dec])
ready = {expect: resampled(expect)}

srv = socket.socket(); srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
srv.bind(('0.0.0.0', port)); srv.listen(1)
print(f'SpyServer stand-in ({device}) on port {port}, {len(iq) / IN_RATE:.1f} s of {path}', flush=True)
c, a = srv.accept()
print('client', a, flush=True)
threading.Thread(target=reader, args=(c,), daemon=True).start()
started.wait()
if not state['on']: sys.exit(0)
rate = max_rate >> state['dec']
out = ready[state['dec']] if state['dec'] in ready else resampled(state['dec'])
print(f'streaming {rate} S/s (decimation {state["dec"]})', flush=True)
peak = max(np.abs(out.real).max(), np.abs(out.imag).max())
s16 = np.empty(len(out) * 2, dtype=np.int16)
s16[0::2] = np.round(out.real / peak * 32767 * level); s16[1::2] = np.round(out.imag / peak * 32767 * level)
if impulse > 0:
    width = max(1, int(rate * 30e-6))
    rng = np.random.default_rng(1)
    for at in range(int(rate * impulse / 2), len(out) - width, int(rate * impulse)):
        burst = rng.choice([-32767, 32767], size=2 * width).astype(np.int16)
        s16[2 * at:2 * (at + width)] = burst
    print(f'impulses: every {impulse} s, {width} samples at full scale; signal peak {level:.2f} of full scale', flush=True)
CHUNK = rate // 100                                        # 10 ms a message
start = time.time(); sent = 0
try:
    while True:
        for i in range(0, len(out), CHUNK):
            c.sendall(msg(101, s16[2 * i:2 * (i + CHUNK)].tobytes()))
            sent += min(CHUNK, len(out) - i)
            ahead = sent / rate - (time.time() - start)
            if ahead > 0: time.sleep(ahead)
        if not loop: break
except OSError:
    pass
print(f'sent {sent / rate:.1f} s', flush=True)
c.close()
