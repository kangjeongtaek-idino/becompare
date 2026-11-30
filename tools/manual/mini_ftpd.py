"""Minimal passive-mode FTP server for testing (read-only).

python mini_ftpd.py ROOT PORT                          plain FTP
python mini_ftpd.py ROOT PORT --tls explicit CERT.pem  FTP over TLS after AUTH TLS (ftpes://)
python mini_ftpd.py ROOT PORT --tls implicit CERT.pem  TLS from the first byte (ftps://)
    --no-mlsd     only the old LIST listing (no MLSD, no FEAT)
    --max-conn N  no more than N connections at a time; a further one is told 421 and closed
    --delay MS    every command is answered MS milliseconds late (a round trip of MS on the control connection)
    --log FILE    one line per data connection: what was sent, whether it was encrypted, and whether the
                  TLS session of the control connection was resumed (many servers insist on that)

CERT.pem holds the certificate and its private key. With TLS a login is refused before AUTH TLS and a
transfer is refused before PROT P."""
import fnmatch, os, socket, ssl, sys, threading, time

ROOT = os.path.abspath(sys.argv[1]); PORT = int(sys.argv[2]); opts = sys.argv[3:]
TLS = opts[opts.index('--tls') + 1] if '--tls' in opts else None
MLSD = '--no-mlsd' not in opts
LOGFILE = opts[opts.index('--log') + 1] if '--log' in opts else None
DELAY = int(opts[opts.index('--delay') + 1]) / 1000 if '--delay' in opts else 0
MAXCONN = int(opts[opts.index('--max-conn') + 1]) if '--max-conn' in opts else 0
active = 0; activelock = threading.Lock()
ctx = None
if TLS:
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(opts[opts.index('--tls') + 2])
loglock = threading.Lock()

def log(text):
    if LOGFILE:
        with loglock, open(LOGFILE, 'a', encoding='utf-8') as f: f.write(text + '\n')

def safe(cwd, arg):
    p = os.path.normpath(os.path.join(ROOT, (arg if arg.startswith('/') else cwd + '/' + arg).lstrip('/')))
    return p if p.startswith(ROOT) else ROOT

def vpath(p):
    r = os.path.relpath(p, ROOT).replace('\\', '/')
    return '/' if r == '.' else '/' + r

def listing(path):
    lines = []
    for n in sorted(os.listdir(path)):
        fp = os.path.join(path, n); st = os.stat(fp)
        recent = time.time() - st.st_mtime < 180 * 86400       # like a real server: old entries show the year, no time
        t = time.strftime('%b %d %H:%M' if recent else '%b %d  %Y', time.gmtime(st.st_mtime))
        d = 'd' if os.path.isdir(fp) else '-'
        lines.append(f'{d}rwxr-xr-x 1 owner group {st.st_size if d == "-" else 0:>10} {t} {n}')
    return ('\r\n'.join(lines) + '\r\n').encode('utf-8')

def machine_listing(path):
    lines = ['type=cdir;modify=20200101000000; .', 'type=pdir;modify=20200101000000; ..']
    for n in sorted(os.listdir(path)):
        fp = os.path.join(path, n); st = os.stat(fp)
        t = time.strftime('%Y%m%d%H%M%S', time.gmtime(st.st_mtime))
        lines.append(f'type=dir;modify={t}; {n}' if os.path.isdir(fp) else f'type=file;size={st.st_size};modify={t}; {n}')
    return ('\r\n'.join(lines) + '\r\n').encode('utf-8')

def handle(c):
    if TLS == 'implicit': c = ctx.wrap_socket(c, server_side=True)
    cwd = '/'; pasv = None; secure = TLS == 'implicit'; private = False
    c.sendall(b'220 mini ftpd\r\n'); f = c.makefile('rb')
    while True:
        line = f.readline()
        if not line: break
        if DELAY: time.sleep(DELAY)
        s = line.decode('utf-8', 'replace').strip(); cmd, _, arg = s.partition(' '); cmd = cmd.upper()
        if cmd == 'AUTH' and TLS == 'explicit' and arg.upper() == 'TLS':
            c.sendall(b'234 go ahead\r\n'); c = ctx.wrap_socket(c, server_side=True); f = c.makefile('rb'); secure = True
        elif TLS and not secure and cmd in ('USER', 'PASS'): c.sendall(b'530 use AUTH TLS first\r\n')
        elif cmd == 'USER': c.sendall(b'331 need password\r\n')
        elif cmd == 'PASS': c.sendall(b'230 logged in\r\n')
        elif cmd == 'PBSZ' and secure: c.sendall(b'200 PBSZ=0\r\n')
        elif cmd == 'PROT' and secure:
            private = arg.upper() == 'P'; c.sendall(b'200 ok\r\n' if arg.upper() in ('P', 'C') else b'504 no\r\n')
        elif cmd == 'FEAT' and MLSD: c.sendall(b'211-Features:\r\n MLST type*;size*;modify*;\r\n UTF8\r\n211 End\r\n')
        elif cmd == 'OPTS': c.sendall(b'200 ok\r\n')
        elif cmd == 'SYST': c.sendall(b'215 UNIX Type: L8\r\n')
        elif cmd == 'PWD': c.sendall(f'257 "{cwd}"\r\n'.encode())
        elif cmd == 'TYPE': c.sendall(b'200 ok\r\n')
        elif cmd == 'CWD':
            p = safe(cwd, arg)
            if os.path.isdir(p): cwd = vpath(p); c.sendall(b'250 ok\r\n')
            else: c.sendall(b'550 no such dir\r\n')
        elif cmd in ('PASV', 'EPSV'):
            pasv = socket.socket(); pasv.bind(('127.0.0.1', 0)); pasv.listen(1); port = pasv.getsockname()[1]
            if cmd == 'PASV': c.sendall(f'227 Entering Passive Mode (127,0,0,1,{port >> 8},{port & 255})\r\n'.encode())
            else: c.sendall(f'229 Entering Extended Passive Mode (|||{port}|)\r\n'.encode())
        elif cmd in ('LIST', 'NLST', 'RETR', 'SIZE', 'MDTM') or (cmd == 'MLSD' and MLSD):
            a = arg
            while a.startswith('-'): a = a.partition(' ')[2]
            p = safe(cwd, a) if a else safe(cwd, '.')
            if cmd == 'SIZE':
                c.sendall(f'213 {os.path.getsize(p)}\r\n'.encode() if os.path.isfile(p) else b'550 no\r\n'); continue
            if cmd == 'MDTM':
                c.sendall(time.strftime('213 %Y%m%d%H%M%S\r\n', time.gmtime(os.path.getmtime(p))).encode() if os.path.exists(p) else b'550 no\r\n'); continue
            if pasv is None: c.sendall(b'425 use PASV\r\n'); continue
            if TLS and not private: c.sendall(b'522 use PROT P\r\n'); continue
            if cmd == 'RETR':
                if not os.path.isfile(p): c.sendall(b'550 no file\r\n'); continue
                data = open(p, 'rb').read()
            elif cmd == 'MLSD':
                if not os.path.isdir(p): c.sendall(b'550 no such dir\r\n'); continue
                data = machine_listing(p)
            else:
                if '*' in a or '?' in a:
                    d = os.path.dirname(p)
                    names = [n for n in sorted(os.listdir(d)) if fnmatch.fnmatch(n, os.path.basename(p))]
                    data = b''.join(listing(d).splitlines(True)[i] for i, n in enumerate(sorted(os.listdir(d))) if n in names)
                elif os.path.isdir(p): data = listing(p)
                else: data = listing(os.path.dirname(p))
            c.sendall(b'150 opening\r\n'); dc, _ = pasv.accept(); pasv.close(); pasv = None
            try:
                if TLS: dc = ctx.wrap_socket(dc, server_side=True)
                log(f'{cmd} {vpath(p)} tls={int(bool(TLS))} reused={int(bool(TLS) and dc.session_reused)}')
                dc.sendall(data)
                if TLS: dc = dc.unwrap()
                dc.close(); c.sendall(b'226 done\r\n')
            except OSError as e:
                log(f'{cmd} {vpath(p)} failed {e}'); c.sendall(b'426 data connection failed\r\n')
        elif cmd == 'QUIT': c.sendall(b'221 bye\r\n'); break
        else: c.sendall(b'502 not implemented\r\n')
    c.close()

def serve(c):
    global active
    with activelock:
        active += 1; refused = MAXCONN and active > MAXCONN
    try:
        if refused:
            log('refused: too many connections')
            if TLS == 'implicit': c = ctx.wrap_socket(c, server_side=True)
            c.sendall(b'421 too many connections\r\n'); c.close()
        else: handle(c)
    except OSError: pass
    finally:
        with activelock: active -= 1

srv = socket.socket(); srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); srv.bind(('127.0.0.1', PORT)); srv.listen(5)
print('listening', PORT, ROOT, flush=True)
while True:
    conn, _ = srv.accept(); threading.Thread(target=serve, args=(conn,), daemon=True).start()
