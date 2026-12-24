"""Network cable for nettest.sh: a Linux TAP interface (10.99.0.1) <-> the emulated Pi's second
serial port, a socket at 127.0.0.1:<port>. Needs root."""
import fcntl, os, select, socket, struct, sys, time

tap = os.open("/dev/net/tun", os.O_RDWR)
fcntl.ioctl(tap, 0x400454CA, struct.pack("16sH", b"rig0", 0x0002 | 0x1000))
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
def addr(req, ip):
    fcntl.ioctl(s, req, struct.pack("16sH2s4s8s", b"rig0", socket.AF_INET, b"", socket.inet_aton(ip), b""))
addr(0x8916, "10.99.0.1")
addr(0x891C, "255.255.255.0")
fcntl.ioctl(s, 0x8914, struct.pack("16sH", b"rig0", 0x1 | 0x40))
for _ in range(100):
    try:
        pi = socket.create_connection(("127.0.0.1", int(sys.argv[1])))
        break
    except OSError:
        time.sleep(0.1)
buf = b""
while True:
    ready, _, _ = select.select([tap, pi], [], [])
    if tap in ready:
        f = os.read(tap, 2000)
        pi.sendall(f.replace(b"\xdb", b"\xdb\xdd").replace(b"\xc0", b"\xdb\xdc") + b"\xc0")
    if pi in ready:
        d = pi.recv(65536)
        if not d:
            break
        *frames, buf = (buf + d).split(b"\xc0")
        for f in frames:
            f = f.replace(b"\xdb\xdc", b"\xc0").replace(b"\xdb\xdd", b"\xdb")
            if len(f) >= 14:
                os.write(tap, f)
