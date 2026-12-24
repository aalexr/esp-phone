#!/usr/bin/env python3
"""Usage: sip_qemu_test.py <build dir> <qemu-system-xtensa>  (./phone.sh test runs it)

Runs the phone firmware in QEMU against a scripted fake SIP server (TCP 5070) and drives
its keypad over the emulated serial port. Prints PASS/FAIL per step."""
import hashlib, os, random, re, socket, subprocess, sys, threading, time

BUILD = sys.argv[1]
QEMU = sys.argv[2]
USER, PASS, REALM = "phone", "secret", "test"
LOG = open(os.path.join(BUILD, "qemu-serial.log"), "w")
serial_buf = []
results = []


def step(name, ok, detail=""):
    results.append((name, ok))
    print(("PASS " if ok else "FAIL ") + name + (f"  ({detail})" if detail and not ok else ""), flush=True)
    if not ok:
        finish()


def finish():
    print("\n%d/%d steps passed" % (sum(r[1] for r in results), len(results)), flush=True)
    try:
        qemu.kill()
    except Exception:
        pass
    os._exit(0 if all(r[1] for r in results) else 1)


# ---------------------------------------------------------------- QEMU + serial
qemu = subprocess.Popen(
    [QEMU, "-M", "esp32s3", "-m", "32M", "-drive", f"file={BUILD}/qemu_flash.bin,if=mtd,format=raw",
     "-drive", f"file={BUILD}/qemu_efuse.bin,if=none,format=raw,id=efuse",
     "-global", "driver=nvram.esp32s3.efuse,property=drive,value=efuse",
     "-global", "driver=timer.esp32s3.timg,property=wdt_disable,value=true",
     "-nic", "user,model=open_eth,hostfwd=udp:127.0.0.1:4000-:4000", "-nographic", "-serial", "tcp:127.0.0.1:5555,server=on,wait=on",
     "-monitor", "none"],
    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

ser = None
for _ in range(50):
    try:
        ser = socket.create_connection(("127.0.0.1", 5555))
        break
    except OSError:
        time.sleep(0.2)
if not ser:
    print("cannot reach QEMU serial"); finish()


def serial_reader():
    while True:
        d = ser.recv(4096)
        if not d:
            return
        t = d.decode(errors="replace")
        serial_buf.append(t)
        LOG.write(t); LOG.flush()


threading.Thread(target=serial_reader, daemon=True).start()


def keys(s):
    for ch in s:
        ser.sendall(ch.encode())
        time.sleep(0.15)


def serial_wait(pattern, timeout=10):
    end = time.time() + timeout
    while time.time() < end:
        if re.search(pattern, "".join(serial_buf)):
            return True
        time.sleep(0.1)
    return False


# ---------------------------------------------------------------- SIP server
srv = socket.socket()
srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
srv.bind(("127.0.0.1", 5070))
srv.listen(1)
srv.settimeout(90)
try:
    conn, _ = srv.accept()
except socket.timeout:
    step("phone connects over TCP", False, "no connection in 90 s");
step("phone connects over TCP", True)
rx = b""


class Msg:
    def __init__(self, raw):
        head, _, body = raw.partition("\r\n\r\n")
        lines = head.split("\r\n")
        self.first = lines[0]
        self.hdrs = []
        for l in lines[1:]:
            n, _, v = l.partition(":")
            self.hdrs.append((n.strip(), v.strip()))
        self.body = body
        self.is_req = not self.first.startswith("SIP/2.0")
        self.method = self.first.split()[0] if self.is_req else None
        self.status = None if self.is_req else int(self.first.split()[1])

    def h(self, name):
        for n, v in self.hdrs:
            if n.lower() == name.lower():
                return v
        return None

    def all(self, name):
        return [v for n, v in self.hdrs if n.lower() == name.lower()]

    def cseq_method(self):
        return self.h("CSeq").split()[1]


def recv_msg(timeout=10):
    global rx
    conn.settimeout(timeout)
    end = time.time() + timeout
    while True:
        rx = rx.lstrip(b"\r\n")
        i = rx.find(b"\r\n\r\n")
        if i >= 0:
            m = re.search(rb"(?im)^(content-length|l)\s*:\s*(\d+)", rx[:i])
            cl = int(m.group(2)) if m else 0
            if len(rx) >= i + 4 + cl:
                raw = rx[:i + 4 + cl].decode()
                rx = rx[i + 4 + cl:]
                return Msg(raw)
        if time.time() > end:
            return None
        try:
            d = conn.recv(4096)
        except socket.timeout:
            return None
        if not d:
            return None
        rx += d


def recv_req(method, timeout=10):
    """Next request of this method; answers stray in-dialog requests is not needed here."""
    m = recv_msg(timeout)
    return m if m and m.is_req and m.method == method else m


def send(s):
    conn.sendall(s.encode())


def respond(req, code, reason, to_tag=None, extra="", body="", ctype="application/sdp"):
    out = f"SIP/2.0 {code} {reason}\r\n"
    for v in req.all("Via"):
        out += f"Via: {v}\r\n"
    out += f"From: {req.h('From')}\r\n"
    to = req.h("To")
    if to_tag and ";tag=" not in to:
        to += f";tag={to_tag}"
    out += f"To: {to}\r\nCall-ID: {req.h('Call-ID')}\r\nCSeq: {req.h('CSeq')}\r\n{extra}"
    if body:
        out += f"Content-Type: {ctype}\r\nContent-Length: {len(body)}\r\n\r\n{body}"
    else:
        out += "Content-Length: 0\r\n\r\n"
    send(out)


def branch():
    return "z9hG4bK" + "%016x" % random.getrandbits(64)


def check_digest(req, header, nonce):
    a = req.h(header)
    if not a:
        return False, "no " + header
    p = dict(re.findall(r'(\w+)="?([^",]+)"?', a))
    ha1 = hashlib.md5(f"{USER}:{REALM}:{PASS}".encode()).hexdigest()
    ha2 = hashlib.md5(f"{req.method}:{p.get('uri')}".encode()).hexdigest()
    exp = hashlib.md5(f"{ha1}:{nonce}:{p.get('nc')}:{p.get('cnonce')}:auth:{ha2}".encode()).hexdigest()
    return p.get("response") == exp and p.get("username") == USER, a


# 10.0.2.2 is this computer as seen from QEMU: the phone's RTP lands on 127.0.0.1:30000 here.
SDP_OFFER = ("v=0\r\no=- 1 1 IN IP4 10.0.2.2\r\ns=-\r\nc=IN IP4 10.0.2.2\r\nt=0 0\r\n"
             "m=audio 30000 RTP/AVP 104 8 101\r\na=rtpmap:104 AMR-WB/16000\r\na=rtpmap:8 PCMA/8000\r\n"
             "a=rtpmap:101 telephone-event/16000\r\n")
SDP_ANSWER = ("v=0\r\no=- 2 1 IN IP4 127.0.0.1\r\ns=-\r\nc=IN IP4 127.0.0.1\r\nt=0 0\r\n"
              "m=audio 30002 RTP/AVP 96\r\na=rtpmap:96 AMR-WB/16000\r\n")

# ---------------------------------------------------------------- media helpers
WB_BITS = [132, 177, 253, 285, 317, 365, 397, 461, 477, 40]
TONE_HZ = 1000


def amrwb_be_to_storage(p):
    """RFC 4867 bandwidth-efficient payload (one frame) -> AMR-WB storage frame."""
    bits = "".join(f"{b:08b}" for b in p)
    ft, q = int(bits[5:9], 2), int(bits[9])
    if ft >= len(WB_BITS):
        return None
    n = WB_BITS[ft]
    fb = bits[10:10 + n].ljust((n + 7) // 8 * 8, "0")
    return bytes([ft << 3 | q << 2]) + bytes(int(fb[i:i + 8], 2) for i in range(0, len(fb), 8))


def tone_ratio(pcm, rate, hz):
    """Energy at hz (Goertzel) relative to total energy, 0..1."""
    import math, struct
    x = struct.unpack(f"<{len(pcm) // 2}h", pcm[: len(pcm) // 2 * 2])
    if len(x) < 1000:
        return 0.0
    c = 2 * math.cos(2 * math.pi * hz / rate)
    s1 = s2 = 0.0
    for v in x:
        s1, s2 = v + c * s1 - s2, s1
    power = (s1 * s1 + s2 * s2 - c * s1 * s2) / len(x) * 2 / len(x)
    total = sum(v * v for v in x) / len(x)
    return power / total if total else 0.0


class RtpEcho:
    """Receives the phone's RTP on 127.0.0.1:30000 and sends every packet straight back."""
    def __init__(self):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(("127.0.0.1", 30000))
        self.sock.settimeout(0.5)
        self.pkts = []
        self.run = True
        threading.Thread(target=self.loop, daemon=True).start()

    def loop(self):
        while self.run:
            try:
                d, _ = self.sock.recvfrom(2048)
            except socket.timeout:
                continue
            self.pkts.append(d)
            self.sock.sendto(d, ("127.0.0.1", 4000))


rtp = RtpEcho()
bridge_wav = os.path.join(BUILD, "bridge-rx.wav")
bridge = subprocess.Popen([sys.executable, os.path.join(os.path.dirname(__file__), "..", "tools", "audio_bridge.py"),
                           "--port", "7001", "--tone", str(TONE_HZ), "--mute", "--once", "--record", bridge_wav],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

# ---------------------------------------------------------------- 1. registration
r1 = recv_msg(30)
step("REGISTER received", bool(r1 and r1.is_req and r1.method == "REGISTER"), r1 and r1.first)
nonce = "%032x" % random.getrandbits(128)
respond(r1, 401, "Unauthorized", to_tag="reg1",
        extra=f'WWW-Authenticate: Digest realm="{REALM}", nonce="{nonce}", qop="auth", algorithm=MD5\r\n')
r2 = recv_msg()
step("REGISTER retried after 401", bool(r2 and r2.method == "REGISTER"))
ok, det = check_digest(r2, "Authorization", nonce)
step("digest Authorization is correct", ok, det)
step("CSeq incremented", int(r2.h("CSeq").split()[0]) == int(r1.h("CSeq").split()[0]) + 1)
contact = re.search(r"<([^>]+)>", r2.h("Contact")).group(1)
# Pretend the phone sits behind NAT: the server saw it as 192.0.2.7:40000.
r2.hdrs = [(n, v.replace(";rport", ";rport=40000;received=192.0.2.7", 1) if n.lower() == "via" else v)
           for n, v in r2.hdrs]
respond(r2, 200, "OK", to_tag="reg1",
        extra=f"Contact: <sip:phone@192.168.1.1:5060>;expires=900, <{contact}>;expires=600\r\n")
step("phone shows registered", serial_wait(r"registered as phone@10\.0\.2\.2 for 600 s"))
r3 = recv_msg()
step("NAT seen: re-REGISTER with the public Contact",
     bool(r3 and r3.method == "REGISTER" and "<sip:phone@192.0.2.7:40000;transport=tcp>;expires=600" in r3.h("Contact")),
     r3 and r3.h("Contact"))
step("old private Contact removed", f"<{contact}>;expires=0" in r3.h("Contact"), r3.h("Contact"))
respond(r3, 200, "OK", to_tag="reg1", extra="Contact: <sip:phone@192.0.2.7:40000;transport=tcp>;expires=600\r\n")

# ---------------------------------------------------------------- 2. OPTIONS + MESSAGE
def request(method, cid, ftag, cseq, extra="", body="", ctype=""):
    out = (f"{method} {contact} SIP/2.0\r\nVia: SIP/2.0/TCP 127.0.0.1:5070;branch={branch()}\r\n"
           f"From: \"Test\" <sip:+4930123456@test>;tag={ftag}\r\nTo: <sip:phone@test>{extra}\r\n"
           f"Call-ID: {cid}\r\nCSeq: {cseq} {method}\r\nMax-Forwards: 70\r\n"
           "Contact: <sip:gw@127.0.0.1:5070;transport=tcp>\r\n")
    if body:
        out += f"Content-Type: {ctype}\r\nContent-Length: {len(body)}\r\n\r\n{body}"
    else:
        out += "Content-Length: 0\r\n\r\n"
    send(out)


request("OPTIONS", "opt1", "o1", 1)
m = recv_msg()
step("OPTIONS answered 200", bool(m and m.status == 200))
request("MESSAGE", "msg1", "m1", 1, body="Hello from the test", ctype="text/plain")
m = recv_msg()
step("MESSAGE answered 200", bool(m and m.status == 200))
step("SMS counted on the idle screen", serial_wait(r"1 new message"))
# A long SMS in two parts, second part first (SMS_CONCAT = ref:total:seq, as the gateway sets it)
request("MESSAGE", "msg2", "m2", 1, extra="\r\nSMS_CONCAT: 7:2:2", body="world, this is part two.", ctype="text/plain")
m = recv_msg()
step("SMS part 2 answered 200", bool(m and m.status == 200))
request("MESSAGE", "msg3", "m3", 1, extra="\r\nSMS_CONCAT: 7:2:1", body="Hello ", ctype="text/plain")
m = recv_msg()
step("SMS part 1 answered 200", bool(m and m.status == 200))
step("parts joined into one message (2 in inbox)", serial_wait(r"message stored \(2 in inbox, was 2\)") and serial_wait(r"2 new messages"))
mark = len("".join(serial_buf))
keys("u")
step("Up opens the inbox at the newest message", serial_wait(r"Inbox 1/2  new[\s\S]*\+4930123456[\s\S]*\|Hello world, this is"))
keys("\r")
step("Call opens it, word-wrapped", serial_wait(r"From \+4930123456[\s\S]*\|Hello world, this is +\|[\s\S]*\|part two\."))
keys("x")
keys("d")
step("Down moves to the older message", serial_wait(r"Inbox 2/2  new"))
keys("#")
step("# deletes it", serial_wait(r"Inbox 1/1"))
keys("x")
step("back on the idle screen, nothing unread", serial_wait(r"\|Ready +\|[^+]*\| +Inbox\|") and "new message" not in "".join(serial_buf)[-400:])

# ---------------------------------------------------------------- 3. incoming call
request("INVITE", "in1", "i1", 1, body=SDP_OFFER, ctype="application/sdp")
m = recv_msg()
step("incoming INVITE gets 180", bool(m and m.status == 180), m and m.first)
totag = re.search(r"tag=([^;>\s]+)", m.h("To")).group(1)
step("screen shows incoming call", serial_wait(r"Incoming call"))
keys("c")
m = recv_msg()
step("Call key answers with 200 OK", bool(m and m.status == 200 and m.cseq_method() == "INVITE"), m and m.first)
step("answer picks AMR-WB at the offered pt 104", "m=audio 4000 RTP/AVP 104\r\n" in m.body and "AMR-WB/16000" in m.body, m.body)
send(f"ACK {contact} SIP/2.0\r\nVia: SIP/2.0/TCP 127.0.0.1:5070;branch={branch()}\r\n"
     f"From: \"Test\" <sip:+4930123456@test>;tag=i1\r\nTo: <sip:phone@test>;tag={totag}\r\n"
     "Call-ID: in1\r\nCSeq: 1 ACK\r\nContent-Length: 0\r\n\r\n")
step("screen shows the call and codec", serial_wait(r"Codec AMR-WB"))
step("PC audio bridge connected", serial_wait(r"PC audio bridge connected"))
time.sleep(8)  # let audio flow: tone -> bridge -> phone (AMR-WB) -> RTP -> echo -> phone -> bridge
pk = list(rtp.pkts)
step("phone sends RTP (AMR-WB, pt 104)", len(pk) > 50 and all((p[1] & 0x7F) == 104 for p in pk), f"{len(pk)} packets")
frames = [amrwb_be_to_storage(p[12:]) for p in pk]
awb = os.path.join(BUILD, "phone-tx.awb")
with open(awb, "wb") as f:
    f.write(b"#!AMR-WB\n" + b"".join(fr for fr in frames if fr))
pcm = subprocess.run(["ffmpeg", "-loglevel", "error", "-i", awb, "-f", "s16le", "-ac", "1", "-ar", "16000", "-"],
                     capture_output=True).stdout
r = tone_ratio(pcm[16000:], 16000, TONE_HZ)  # skip the first 0.5 s (codec start-up)
step(f"ffmpeg decodes the phone's AMR-WB as a {TONE_HZ} Hz tone", r > 0.5, f"tone ratio {r:.2f}, {len(pcm) // 32000} s")
m_stats = re.findall(r"encode (\d+) us, decode (\d+) us", "".join(serial_buf))
if m_stats:
    print(f"     codec time in QEMU per 20 ms frame: encode {m_stats[-1][0]} us, decode {m_stats[-1][1]} us", flush=True)
keys("5")
m = recv_msg()
step("digit sends DTMF INFO", bool(m and m.method == "INFO" and "Signal=5" in m.body), m and m.first)
respond(m, 200, "OK")
send(f"BYE {contact} SIP/2.0\r\nVia: SIP/2.0/TCP 127.0.0.1:5070;branch={branch()}\r\n"
     f"From: \"Test\" <sip:+4930123456@test>;tag=i1\r\nTo: <sip:phone@test>;tag={totag}\r\n"
     "Call-ID: in1\r\nCSeq: 2 BYE\r\nContent-Length: 0\r\n\r\n")
m = recv_msg()
step("BYE answered 200", bool(m and m.status == 200 and m.cseq_method() == "BYE"))
try:
    bridge.wait(timeout=5)
except subprocess.TimeoutExpired:
    bridge.kill()
import wave
with wave.open(bridge_wav) as w:
    rx_wav = w.readframes(w.getnframes())
r = tone_ratio(rx_wav[len(rx_wav) // 6 * 2:], 16000, TONE_HZ)
step(f"echoed RTP decoded by the phone reaches the PC bridge as {TONE_HZ} Hz", r > 0.5,
     f"tone ratio {r:.2f}, {len(rx_wav) // 32000} s")
rtp.run = False
step("screen shows call ended", serial_wait(r"Call ended"))
time.sleep(3)

# ---------------------------------------------------------------- 4. outgoing call with 407
keys("030555\r")
inv = recv_msg()
step("dialling sends INVITE", bool(inv and inv.method == "INVITE" and inv.first.startswith("INVITE sip:030555@")),
     inv and inv.first)
step("offer lists AMR-WB, AMR, PCMU, PCMA", "m=audio 4000 RTP/AVP 96 97 0 8" in inv.body, inv.body)
nonce2 = "%032x" % random.getrandbits(128)
respond(inv, 407, "Proxy Authentication Required", to_tag="t407",
        extra=f'Proxy-Authenticate: Digest realm="{REALM}", nonce="{nonce2}", qop="auth"\r\n')
ack = recv_msg()
step("407 is ACKed", bool(ack and ack.method == "ACK" and ack.h("Via") and
                         re.search(r"branch=([^;]+)", ack.h("Via")).group(1) ==
                         re.search(r"branch=([^;]+)", inv.h("Via")).group(1)), ack and ack.first)
inv2 = recv_msg()
step("INVITE resent with credentials", bool(inv2 and inv2.method == "INVITE"))
ok, det = check_digest(inv2, "Proxy-Authorization", nonce2)
step("Proxy-Authorization digest is correct", ok, det)
respond(inv2, 100, "Trying")
respond(inv2, 180, "Ringing", to_tag="out1", extra="Contact: <sip:gw@127.0.0.1:5070;transport=tcp>\r\n")
step("screen shows ringing", serial_wait(r"Ringing\.\.\."))
respond(inv2, 200, "OK", to_tag="out1", extra="Contact: <sip:gw@127.0.0.1:5070;transport=tcp>\r\n", body=SDP_ANSWER)
ack = recv_msg()
step("200 OK is ACKed to the Contact", bool(ack and ack.method == "ACK" and ack.first.startswith("ACK sip:gw@127.0.0.1")),
     ack and ack.first)
step("screen shows the outgoing call", serial_wait(r"In call.*\n.*030555", 5) or serial_wait(r"Codec AMR-WB", 1))
keys("x")
bye = recv_msg()
step("End key sends BYE", bool(bye and bye.method == "BYE" and "tag=out1" in bye.h("To")), bye and bye.first)
respond(bye, 200, "OK")
time.sleep(3)

# ---------------------------------------------------------------- 5. cancel while ringing
keys("123\r")
inv = recv_msg()
step("second call INVITE", bool(inv and inv.method == "INVITE"))
respond(inv, 100, "Trying")
respond(inv, 180, "Ringing", to_tag="c1")
time.sleep(0.5)
keys("x")
can = recv_msg()
step("End while ringing sends CANCEL", bool(can and can.method == "CANCEL" and can.h("CSeq").split()[0] == inv.h("CSeq").split()[0]),
     can and can.first)
respond(can, 200, "OK")
respond(inv, 487, "Request Terminated", to_tag="c1")
ack = recv_msg()
step("487 is ACKed", bool(ack and ack.method == "ACK"))
time.sleep(3)

# ---------------------------------------------------------------- 6. settings menu
keys("o")
step("OK opens the settings list, first row selected",
     serial_wait(r"Settings 1/8 +\|\s*>Server +10\.0\.2\.2\|\s*\|Port +5070\|\s*\|Transport +TCP\|"))
keys("ddddd")
step("the list scrolls; the password is not shown",
     serial_wait(r"Settings 6/8 +\|\s*\|User +phone\|\s*\|Auth name +\(as user\)\|\s*>Password +\*{8}\|"))
keys("l")
step("Left leaves the menu", serial_wait(r"\|Ready +\|[^+]*\+-+\+\s*$"))
keys("dddd")
step("User name shows the current one", serial_wait(r"Settings 4/8 +\|\s*\|Port +5070\|\s*\|Transport +TCP\|\s*>User +phone\|"))
keys("r")
step("Right opens the editor in 123 mode", serial_wait(r"\|User +123\|\s*\|phone_ "))
keys("2")            # 123 mode: the digit itself
step("digit typed", serial_wait(r"\|phone2_ "))
keys("*")            # -> abc
keys("22")           # multi-tap: a, then b
step("multi-tap: 2 twice types b", serial_wait(r"\|User +abc\|\s*\|phone2b_ "))
time.sleep(1.3)      # let the character settle
keys("2")
step("after a pause the same key starts a new character", serial_wait(r"\|phone2ba_ "))
keys("#")
step("# types a symbol", serial_wait(r"\|phone2ba\._ "))
keys("xxx")          # delete ".", "a", "b"
step("End deletes", serial_wait(r"\|phone2_ +\|(?![\s\S]*\|phone2ba\._ )"))
keys("ll")           # cursor two to the left
step("Left moves the cursor", serial_wait(r"\|phon\|e2 "))
keys("33r3")         # abc mode: e (twice 3), Right ends it, d
step("typing at the cursor; Right allows the same key again", serial_wait(r"\|phoned\|e2 "))
keys("xx\x1b[C\x1b[C")   # delete both again, arrow keys to the end
step("arrow keys work on the console", serial_wait(r"\|phone2_ +\|[^_]*$"))
keys("o")
step("Call keeps it", serial_wait(r"Settings 4/8 +\|[^>]*>User +phone2\|") and serial_wait(r"settings saved"))
keys("x")
step("leaving the menu applies it", serial_wait(r"account changed: phone2@10\.0\.2\.2:5070"))
srv.settimeout(20)
try:
    conn, _ = srv.accept()
    rx = b""
    ok = True
except socket.timeout:
    ok = False
step("phone reconnects", ok)
USER = "phone2"
r1 = recv_msg(20)
step("REGISTER as the new user", bool(r1 and r1.method == "REGISTER" and "<sip:phone2@10.0.2.2>" in r1.h("To")), r1 and r1.h("To"))
nonce = "%032x" % random.getrandbits(128)
respond(r1, 401, "Unauthorized", to_tag="reg2",
        extra=f'WWW-Authenticate: Digest realm="{REALM}", nonce="{nonce}", qop="auth", algorithm=MD5\r\n')
r2 = recv_msg()
ok, det = check_digest(r2, "Authorization", nonce) if r2 else (False, "no REGISTER")
step("digest uses the new user name", ok and 'username="phone2"' in r2.h("Authorization"), det)
contact = re.search(r"<([^>]+)>", r2.h("Contact")).group(1)
respond(r2, 200, "OK", to_tag="reg2", extra=f"Contact: <{contact}>;expires=600\r\n")
step("registered again, shown on screen", serial_wait(r"registered as phone2@10\.0\.2\.2") and serial_wait(r"\|phone2 +\|\s*\|-+\|\s*\|Ready"))
finish()
