"""Minimal read-only SFTP (version 3) server on standard input / output, for testing.

It stands where "ssh -s host sftp" would: the application starts it through BC_SFTP_SERVER and speaks
SFTP packets on its pipes. There is no SSH here (no encryption, no login).

python mini_sftpd.py ROOT [--delay MS] [--short] [--shuffle]
    --delay MS   every reply leaves MS milliseconds after its request arrived (a round trip of MS);
                 requests that are under way together wait together, as on a real line
    --short      reads return less than was asked for now and then (a server may)
    --shuffle    replies to requests that are under way together leave in another order (a server may)
    --die-once FILE N   the first server started with this FILE ends without a word after N requests
                 (a connection that breaks in the middle); FILE marks that it has happened

Remote paths are relative to ROOT: "/a/b" is ROOT/a/b."""
import os, queue, stat, struct, sys, threading, time

ROOT = os.path.abspath(sys.argv[1]); opts = sys.argv[2:]
DELAY = int(opts[opts.index('--delay') + 1]) / 1000 if '--delay' in opts else 0
SHORT = '--short' in opts; SHUFFLE = '--shuffle' in opts
DIE = 0
if '--die-once' in opts:
    marker = opts[opts.index('--die-once') + 1]
    if not os.path.exists(marker):
        open(marker, 'w').close(); DIE = int(opts[opts.index('--die-once') + 2])
INIT, VERSION, OPEN, CLOSE, READ, LSTAT, FSTAT, OPENDIR, READDIR, REALPATH, STAT = 1, 2, 3, 4, 5, 7, 8, 11, 12, 16, 17
STATUS, HANDLE, DATA, NAME, ATTRS = 101, 102, 103, 104, 105
OK, EOF, NO_SUCH_FILE, FAILURE, UNSUPPORTED = 0, 1, 2, 4, 8
inp = sys.stdin.buffer; out = sys.stdout.buffer
replies = queue.Queue()

def u32(v): return struct.pack('>I', v)
def s(b): return u32(len(b)) + b

def local(path):
    p = os.path.normpath(os.path.join(ROOT, path.decode('utf-8').lstrip('/')))
    return p if p == ROOT or p.startswith(ROOT + os.sep) else ROOT

def attrs(p):
    st = os.stat(p)
    perm = (0o040755 if stat.S_ISDIR(st.st_mode) else 0o100644)
    return u32(0x0D) + struct.pack('>Q', st.st_size) + u32(perm) + u32(int(st.st_atime)) + u32(int(st.st_mtime))

def status(rid, code): return bytes([STATUS]) + u32(rid) + u32(code) + s(b'') + s(b'')

def writer():
    while True:
        batch = [replies.get()]
        if SHUFFLE:
            time.sleep(0.02)
            while not replies.empty(): batch.append(replies.get())
            batch.reverse()
        for due, packet in batch:
            wait = due - time.monotonic()
            if wait > 0: time.sleep(wait)
            out.write(u32(len(packet)) + packet)
        out.flush()

def read_exact(n):
    b = b''
    while len(b) < n:
        c = inp.read(n - len(b))
        if not c: os._exit(0)
        b += c
    return b

threading.Thread(target=writer, daemon=True).start()
handles = {}; serial = 0
while True:
    n = struct.unpack('>I', read_exact(4))[0]; body = read_exact(n); due = time.monotonic() + DELAY
    if DIE:
        DIE -= 1
        if not DIE: os._exit(1)
    kind = body[0]
    if kind == INIT:
        replies.put((due, bytes([VERSION]) + u32(3))); continue
    rid = struct.unpack('>I', body[1:5])[0]; ln = struct.unpack('>I', body[5:9])[0]; arg = body[9:9 + ln]; rest = body[9 + ln:]
    try:
        if kind == REALPATH:
            v = '/' + os.path.relpath(local(arg if arg != b'.' else b'/'), ROOT).replace('\\', '/')
            v = ('/' if v == '/.' else v).encode('utf-8')
            reply = bytes([NAME]) + u32(rid) + u32(1) + s(v) + s(v) + u32(0)
        elif kind in (STAT, LSTAT):
            reply = bytes([ATTRS]) + u32(rid) + attrs(local(arg))
        elif kind == FSTAT:
            reply = bytes([ATTRS]) + u32(rid) + attrs(handles[arg].name)
        elif kind == OPENDIR:
            p = local(arg)
            if not os.path.isdir(p): raise FileNotFoundError
            serial += 1; h = b'd%d' % serial; handles[h] = [p, sorted(os.listdir(p))]
            reply = bytes([HANDLE]) + u32(rid) + s(h)
        elif kind == READDIR:
            p, names = handles[arg]
            if not names: reply = status(rid, EOF)
            else:
                part, handles[arg][1] = names[:3], names[3:]          # several packets for one directory
                reply = bytes([NAME]) + u32(rid) + u32(len(part))
                for name in part:
                    b = name.encode('utf-8'); reply += s(b) + s(b) + attrs(os.path.join(p, name))
        elif kind == OPEN:
            p = local(arg)
            if not os.path.isfile(p): raise FileNotFoundError
            serial += 1; h = b'f%d' % serial; handles[h] = open(p, 'rb')
            reply = bytes([HANDLE]) + u32(rid) + s(h)
        elif kind == READ:
            offset, length = struct.unpack('>QI', rest[:12])
            if SHORT and (offset // 1000) % 3 == 0: length = max(1, length // 3)
            f = handles[arg]; f.seek(offset); data = f.read(length)
            reply = bytes([DATA]) + u32(rid) + s(data) if data else status(rid, EOF)
        elif kind == CLOSE:
            h = handles.pop(arg)
            if hasattr(h, 'close'): h.close()
            reply = status(rid, OK)
        else: reply = status(rid, UNSUPPORTED)
    except FileNotFoundError: reply = status(rid, NO_SUCH_FILE)
    except (OSError, KeyError): reply = status(rid, FAILURE)
    replies.put((due, reply))
