#!/usr/bin/env python3
"""Replay the decoded stock OLT<->ONU OMCI trace through omcid's core.

usage: test_replay.py SIM TRACE_DIR

TRACE_DIR holds olt-trace-a.txt and olt-trace-b-alarms.txt, the decoded and
redacted capture of the ISP's OLT talking to the stock ONU (kept outside the
repository; see notes/research/omci.md, "Tests"). Every OLT>ONU request is
rebuilt from its decoded form and fed to SIM (tests/omci-sim.c). Each answer
is decoded the same way the trace was (identity values redacted, trailing
zeros trimmed) and compared with the stock ONU's answer: message type,
result code, embedded ME class/instance/mask and attribute bytes. Frames
the stock ONU sent on its own (alarms) are produced by the matching event
(LAN link, WAN state) and compared the same way.

Identity: the simulated unit gets a FAKE factory record (vendor ALCL,
serial 0BADF00D, MAC 02:10:20:30:40:50). The debug log is checked for any of
those bytes; a hit fails the test.
"""
import json
import os
import re
import subprocess
import sys
import tempfile

SENS = {256, 65296, 65335}          # values never compared (identity)
FAKE_VSSN = bytes.fromhex('0badf00d')
FAKE_MAC = bytes.fromhex('021020304050')
MT = {'Create': 4, 'Delete': 6, 'Set': 8, 'Get': 9, 'GetAllAlarms': 11, 'GetAllAlarmsNext': 12,
      'MibUpload': 13, 'MibUploadNext': 14, 'MibReset': 15, 'Alarm': 16, 'AVC': 17, 'Test': 18,
      'StartSwDownload': 19, 'DownloadSection': 20, 'EndSwDownload': 21, 'ActivateImage': 22,
      'CommitImage': 23, 'SynchronizeTime': 24, 'Reboot': 25, 'GetNext': 26, 'GetCurrentData': 28,
      'SetTable': 29}
NAME = {v: k for k, v in MT.items()}
LINE = re.compile(r'^\s*\S+ (OLT>ONU|ONU>OLT) tci ([0-9a-f]{4}) (\w+?)\s*(AR|AK|)\s+.*?\((\d+)\) '
                  r'inst 0x([0-9a-f]{4})  (.*)$')


def scrub(b):
    """the trace's value rendering: hex, serial/MAC redacted, zeros trimmed"""
    h = ' '.join('%02x' % x for x in b)
    h = re.sub(r'41 4c 43 4c( [0-9a-f]{2}){4}', 'ALCL <serial>', h)
    h = h.replace(' '.join('%02x' % x for x in FAKE_MAC), '<mac>')
    return h.rstrip(' 0') or '0'


def red(cls, b):
    return '<%d bytes values redacted>' % len(b) if cls in SENS else scrub(b)


def unscrub(s, n):
    """decoded value text -> n bytes (redacted parts become fake/zero bytes)"""
    s = s.strip()
    m = re.match(r'<(\d+) bytes values redacted>', s)
    if m:
        return bytes(n)
    if s == '0':
        return bytes(n)
    s = s.replace('ALCL <serial>', '41 4c 43 4c ' + ' '.join('%02x' % x for x in FAKE_VSSN))
    s = s.replace('<mac>', ' '.join('%02x' % x for x in FAKE_MAC))
    t = s.split()
    if t and len(t[-1]) == 1:
        t[-1] += '0'           # rstrip(' 0') also ate the low nibble
    b = bytes(int(x, 16) for x in t)
    return b + bytes(n - len(b))


def upload_seq(body):
    return int.from_bytes(unscrub(body[2:], 32)[0:2], 'big')


def build_request(tci, kind, cls, inst, body):
    f = bytearray(40)
    f[0:2] = tci.to_bytes(2, 'big')
    f[2] = 0x40 | MT[kind]
    f[3] = 0x0a
    f[4:6] = cls.to_bytes(2, 'big')
    f[6:8] = inst.to_bytes(2, 'big')
    if kind == 'Set':
        m = re.match(r'mask ([0-9a-f]{4}) vals (.*)$', body)
        f[8:10] = bytes.fromhex(m.group(1))
        f[10:40] = unscrub(m.group(2), 30)
    elif kind in ('Get', 'GetCurrentData'):
        f[8:10] = bytes.fromhex(re.match(r'mask ([0-9a-f]{4})', body).group(1))
    elif kind == 'Create':
        f[8:40] = unscrub(re.match(r'vals (.*)$', body).group(1), 32)
    else:
        f[8:40] = unscrub(re.match(r'c (.*)$', body).group(1), 32)
    return bytes(f)


def decode(f):
    """one ONU>OLT frame -> (tci, kind, flags, cls, inst, body) as the trace has it"""
    tci, mt = f[0] << 8 | f[1], f[2]
    cls, inst, c = f[4] << 8 | f[5], f[6] << 8 | f[7], f[8:40]
    kind = NAME.get(mt & 0x1f, 'type%d' % (mt & 0x1f))
    flags = ('AR' if mt & 0x40 else '') + ('AK' if mt & 0x20 else '')
    if kind == 'MibUploadNext' and flags == 'AK':
        ec, ei, em = c[0] << 8 | c[1], c[2] << 8 | c[3], c[4] << 8 | c[5]
        body = 'MIB: (%d) inst 0x%04x mask %04x vals %s' % (ec, ei, em, red(ec, c[6:]))
    elif kind in ('Get', 'GetCurrentData') and flags == 'AK':
        body = 'result %d mask %02x%02x vals %s' % (c[0], c[1], c[2], red(cls, c[3:]))
    elif flags == 'AK':
        body = 'result %d %s' % (c[0], scrub(c[1:]))
    else:
        body = 'c %s' % red(cls, c)
    return tci, kind, flags, cls, inst, body


def norm_expected(body):
    # drop the trace's ME names inside "MIB: name(cls)" so only numbers compare
    return re.sub(r'^MIB: .*?\((\d+)\) inst', r'MIB: (\1) inst', body)


class Sim:
    def __init__(self, exe, root, log):
        self.p = subprocess.Popen([exe, '-v', '-r', root], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=log, text=True, bufsize=1)

    def cmd(self, line):
        self.p.stdin.write(line + '\n')
        self.p.stdin.flush()
        out = []
        while True:
            r = self.p.stdout.readline()
            if not r:
                raise RuntimeError('simulator exited')
            r = r.rstrip('\n')
            if r == '.':
                return out
            out.append(r)

    def frames(self, line):
        return [bytes.fromhex(x[2:]) for x in self.cmd(line) if x.startswith('O ')]

    def close(self):
        self.p.stdin.close()
        self.p.wait()


def fake_root(d):
    """etc/config + a fake ri partition reachable the way identity.c reads it"""
    os.makedirs(d + '/etc/config')
    os.makedirs(d + '/proc')
    os.makedirs(d + '/sys/bus/nvmem/devices/mtd9')
    with open(d + '/etc/config/g1425mb-gpon', 'w') as f:
        f.write("config identity 'identity'\n\toption serial ''\n\toption loid ''\n")
    with open(d + '/proc/mtd', 'w') as f:
        f.write('dev:    size   erasesize  name\nmtd9: 00040000 00020000 "ri"\n')
    ri = bytearray(b'\xff' * 0x100)
    ri[0x02:0x06] = b'ALCL'
    ri[0x08:0x14] = b'TESTHW000000'
    ri[0x30:0x38] = b'TESTMODL'
    ri[0x3e:0x44] = FAKE_MAC
    ri[0x4a:0x4e] = b'XXXX'
    ri[0x58:0x5c] = FAKE_VSSN
    ri[0x7c:0x7e] = ((-sum(ri[0:0x7c])) & 0xffff).to_bytes(2, 'little')
    with open(d + '/sys/bus/nvmem/devices/mtd9/nvmem', 'wb') as f:
        f.write(bytes(ri) + b'\xff' * 0x100)


def main():
    exe, tdir = sys.argv[1], sys.argv[2]
    tmp = tempfile.mkdtemp(prefix='omci-replay-')
    root = tmp + '/root'
    fake_root(root)
    logpath = tmp + '/debug.log'
    log = open(logpath, 'w')
    sim = Sim(exe, root, log)
    fails, compared = [], 0

    def check(where, got, exp):
        nonlocal compared
        compared += 1
        if got != exp:
            fails.append('%s\n      stock: %s\n      omcid: %s' % (where, exp, got))

    # stock state at the time of the trace: LAN1 up at 100 Mb/s full duplex
    sim.cmd('LINK 0 up 100 full')
    r = sim.frames('F ' + build_request(0x5000, 'MibReset', 2, 0, 'c 0').hex())
    check('MIB reset', decode(r[0])[5] if r else None, 'result 0 0')
    r = sim.frames('F ' + build_request(0x5001, 'MibUpload', 2, 0, 'c 0').hex())
    ncmd = int.from_bytes(r[0][8:10], 'big') if r else -1

    lines = []
    for name in ('olt-trace-a.txt', 'olt-trace-b-alarms.txt'):
        for ln in open(os.path.join(tdir, name), encoding='utf-8'):
            m = LINE.match(ln.rstrip('\n'))
            if m:
                lines.append((name, m.groups()))
            elif ln.strip():
                fails.append('unparsed trace line in %s: %.60s' % (name, ln))
    # the trace's last upload-next is the end of stock's MIB: same length
    seqs = [upload_seq(g[6]) for _, g in lines if g[0] == 'OLT>ONU' and g[2] == 'MibUploadNext']
    check('MIB upload command count', ncmd, max(seqs) + 1)

    pending = []        # our frames not yet matched
    alarm_events = {('a', 1): 'LINK 0 down', ('a', 2): 'LINK 0 up 100 full',
                    ('b', 1): 'WAN down', ('b', 2): 'WAN auth'}
    alarm_n = {'a': 0, 'b': 0}
    first = True
    for name, (d, tci, kind, flags, cls, inst, body) in lines:
        tci, cls, inst = int(tci, 16), int(cls), int(inst, 16)
        where = '%s tci %04x %s %s(%d) inst 0x%04x' % (name, tci, kind, flags, cls, inst)
        if d == 'OLT>ONU':
            pending = sim.frames('F ' + build_request(tci, kind, cls, inst, body).hex())
            first = False
            continue
        if first and kind == 'MibUploadNext':
            # the log starts with an answer whose request was cut off: ask
            # for the sequence number before the next request's
            nxt = next(g for _, g in lines if g[0] == 'OLT>ONU')
            seq = upload_seq(nxt[6]) - 1
            req = build_request(tci, 'MibUploadNext', 2, 0, 'c %02x %02x' % (seq >> 8, seq & 0xff))
            pending = sim.frames('F ' + req.hex())
            first = False
        if flags == '' and kind == 'Alarm':
            k = 'a' if name.endswith('-a.txt') else 'b'
            alarm_n[k] += 1
            pending = sim.frames(alarm_events[(k, alarm_n[k])])
        if not pending:
            fails.append('%s: omcid sent nothing' % where)
            continue
        g = decode(pending.pop(0))
        check(where, (g[0], g[1], g[2], g[3], g[4], g[5]),
              (tci, kind, flags, cls, inst, norm_expected(body)))

    dp = json.loads(sim.cmd('DP')[0])
    stat = sim.cmd('STAT')[0]
    sim.close()
    log.close()
    with open(tmp + '/datapath.json', 'w') as f:
        json.dump(dp, f, indent=1)

    # the datapath the trace provisions
    wan = {w['name']: w for w in dp['wan']}
    exp = [
        ('provisioned', dp['provisioned'] is True),
        ('T-CONT 0x8001 has alloc-ID 267', {'me': 0x8001, 'alloc_id': 267} in dp['tconts']),
        ('internet on pon0.4051 (PPPoE), OLT VLAN 2513', wan['internet']['device'] == 'pon0.4051' and
         wan['internet']['proto'] == 'pppoe' and wan['internet']['omci'] and wan['internet']['network_vid'] == 2513),
        ('VLAN 4052 listed (local second WAN, not passed by the OLT rules)',
         wan.get('wan2', {}).get('vid') == 4052 and wan['wan2']['omci'] is False),
        ('4051 -> 2513 via GEM 267 for every PCP', any(v['router_vid'] == 4051 and v['action'] == 'translate'
         and v['network_vid'] == 2513 and v['gem_by_pcp'] == [267] * 8 for v in dp['vlans'])),
        ('untagged -> push 2513 PCP 0', any(v['router_vid'] == 'untagged' and v['action'] == 'push'
         and v['network_vid'] == 2513 and v['pcp'] == 0 for v in dp['vlans'])),
        ('other single tags dropped', dp['defaults']['single_tagged'] == 'drop'),
        ('downstream egress tag 4051', dp['ds_egress_vid'] == 4051),
        ('multicast GEM 2047, 224.0.0.0-239.255.255.255', dp['multicast'] == [
            {'gem_port': 2047, 'from': '224.0.0.0', 'to': '239.255.255.255'}]),
        ('multicast arrives on router VLAN 4051', dp['multicast_router_vid'] == 4051),
        ('IGMPv3, unauthorized joins forwarded', dp['igmp'] and dp['igmp']['version'] == 3 and
         dp['igmp']['unauthorized_join'] == 'forward'),
        ('GEM 2047 multicast, 2046 broadcast, 267 unicast', {(g['port'], g['role']) for g in dp['gem_ports']} ==
         {(2047, 'multicast'), (2046, 'broadcast'), (267, 'unicast')}),
    ]
    for what, ok in exp:
        compared += 1
        if not ok:
            fails.append('datapath: ' + what)
    if 'ram_write_opens 0 ' not in stat:
        fails.append('files were opened for writing: ' + stat)

    # identity must never reach the log
    text = open(logpath, encoding='utf-8', errors='replace').read()
    for needle in (FAKE_VSSN.hex(), ' '.join('%02x' % x for x in FAKE_VSSN), FAKE_MAC.hex(),
                   ' '.join('%02x' % x for x in FAKE_MAC), '0BADF00D'):
        if needle.lower() in text.lower():
            fails.append('identity bytes in the debug log: ' + needle)
    compared += 1

    print('replay: %d frames from the trace, %d checks, %d failed (datapath: %s)' %
          (sum(1 for _, g in lines if g[0] == 'ONU>OLT'), compared, len(fails), tmp + '/datapath.json'))
    for f in fails[:40]:
        print('FAIL ' + f)
    if os.environ.get('OMCI_DATAPATH_OUT'):
        with open(os.environ['OMCI_DATAPATH_OUT'], 'w') as f:
            json.dump(dp, f)
    sys.exit(1 if fails else 0)


if __name__ == '__main__':
    main()
