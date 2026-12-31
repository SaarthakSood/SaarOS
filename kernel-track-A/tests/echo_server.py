import socket, sys
s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(("0.0.0.0", int(sys.argv[1]))); s.listen(1)
c, _ = s.accept()
c.settimeout(10)
d = c.recv(4096)
c.sendall(d)
try:
    c.recv(1)
except Exception:
    pass
c.close()
