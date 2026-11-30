"""FTPS / SFTP sides of Folder Compare (gui/remote.c) against servers on this machine.

FTPS: tools/manual/mini_ftpd.py with the self-signed certificate tools/manual/test_cert.pem.
SFTP: the sftp-server that comes with Git for Windows, put on the pipes in place of "ssh -s host sftp"
      (BC_SFTP_SERVER). That covers the SFTP packets, not the SSH connection itself; without Git for
      Windows the SFTP cases are skipped and say so.
Nothing leaves the machine."""
from pathlib import Path
import ctypes, hashlib, os, re, shutil, socket, ssl, subprocess, sys, time

ROOT = Path(__file__).resolve().parents[1]
CERT = ROOT / "tools/manual/test_cert.pem"


def _fingerprint():
    pem = CERT.read_text()
    der = ssl.PEM_cert_to_DER_cert(pem[:pem.index("-----END CERTIFICATE-----") + 25])
    return ":".join("%02X" % b for b in hashlib.sha256(der).digest())


def _tree(root):
    """A tree whose times are whole minutes (the old FTP listing has no seconds); one file is old enough
    for the listing form that shows a year instead of a time."""
    now = (int(time.time()) // 60) * 60
    old = (now - 800 * 86400) // 86400 * 86400
    files = {
        "a.txt": (b"alpha\r\n", now - 3600),
        "empty.dat": (b"", now - 7200),
        "name with spaces.txt": (b"spaces", now - 86400 * 3),
        "sub/\ud55c\uae00 \uc774\ub984.txt": ("\uac00\ub098\ub2e4\n".encode("utf-8") * 4000, now - 86400 * 20),
        "sub/deep/big.bin": (bytes((i * 7 + i // 251) & 255 for i in range(1000003)), now - 86400 * 40),
        "sub/deep/old.txt": (b"written long ago", old),
    }
    for name, (data, mtime) in files.items():
        p = root / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)
        os.utime(p, (mtime, mtime))
    (root / "empty").mkdir()


def _free_port():
    s = socket.socket(); s.bind(("127.0.0.1", 0)); p = s.getsockname()[1]; s.close()
    return p


class _Server:
    def __init__(self, root, log, *opts):
        self.port = _free_port(); self.log = log
        if log.exists(): log.unlink()
        self.proc = subprocess.Popen([sys.executable, str(ROOT / "tools/manual/mini_ftpd.py"), str(root), str(self.port), *opts, "--log", str(log)],
                                     stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, creationflags=subprocess.CREATE_NO_WINDOW)
        self.proc.stdout.readline()

    def lines(self):
        return self.log.read_text(encoding="utf-8").splitlines() if self.log.exists() else []

    def stop(self):
        self.proc.kill(); self.proc.wait()


def _sftp_server():
    for base in [os.environ.get("ProgramFiles", r"C:\Program Files"), os.environ.get("ProgramW6432", "")]:
        p = Path(base) / "Git/usr/lib/ssh/sftp-server.exe" if base else None
        if p and p.exists(): return p
    return None


def _msys(path):
    p = str(path).replace("\\", "/")
    return "/" + p[0].lower() + p[2:]


def remote_checks(test_exe, app_exe, work, env):
    work.mkdir()
    tree = work / "tree"; _tree(tree)
    ini = work / "settings.ini"
    fp = _fingerprint()
    total = 0; extra = 0

    def unit(*args, e=env, timeout=120):
        nonlocal total
        r = subprocess.run([str(test_exe), *map(str, args)], cwd=work, env=e, capture_output=True, text=True, encoding="utf-8", errors="replace",
                           timeout=timeout, creationflags=subprocess.CREATE_NO_WINDOW)
        with open(work / "test_remote.log", "a", encoding="utf-8") as f: f.write(" ".join(map(str, args)) + "\n" + r.stdout + r.stderr)
        m = re.search(r"(\d+) checks, 0 failures", r.stdout)
        assert r.returncode == 0 and m, (args, r.returncode, r.stdout, r.stderr)
        total += int(m.group(1))

    def trust(port, value, more=""):
        ini.write_text(f"[RemoteTrust]\n127.0.0.1:{port}={value}\n" + more, encoding="utf-16")

    def trusted():
        return ini.exists() and fp in ini.read_text(encoding="utf-16")

    def passed(name):
        nonlocal extra
        extra += 1; print("PASS", name)

    unit("urls")
    # --- FTPS, explicit TLS, the machine listing (MLSD)
    s = _Server(tree, work / "ftpes.log", "--tls", "explicit", CERT)
    url = f"ftpes://user:secret@127.0.0.1:{s.port}/"
    ini.write_text("[Options]\n", encoding="utf-16")     # the settings file of the application is UTF-16
    unit("open", url, ini, 1, "yes", "fail", 0)          # unattended: an unknown certificate is refused, nobody is asked
    assert not trusted(); passed("an unattended run does not accept an unknown certificate")
    unit("open", url, ini, 0, "no", "fail", 1)           # interactive: asked, declined
    assert not trusted(); passed("a declined certificate is not remembered")
    unit("open", url, ini, 0, "yes", "ok", 1)            # interactive: asked, accepted
    assert trusted(); passed("an accepted certificate is remembered by its fingerprint")
    unit("open", url, ini, 0, "no", "ok", 0)             # remembered: not asked again
    trust(s.port, fp.replace(fp[:2], "00" if fp[:2] != "00" else "01", 1))
    unit("open", url + "changed", ini, 0, "no", "fail", 1)   # another certificate than the remembered one
    trust(s.port, fp)
    before = len(s.lines())
    unit("tree", url, ini, tree, 1)
    data = s.lines()[before:]
    assert len(data) > 10 and all("tls=1 reused=1" in l for l in data), data
    passed("every FTPS data connection is encrypted and resumes the TLS session of the control connection")
    assert any(l.startswith("MLSD") for l in data) and not any(l.startswith("LIST") for l in data)
    # the application itself, unattended
    def app(name, args, expected, e=env):
        r = subprocess.run([str(app_exe), *map(str, args)], cwd=work, env=e, timeout=60, creationflags=subprocess.CREATE_NO_WINDOW)
        assert r.returncode == expected, (name, args, r.returncode, expected)
        passed(name)
    lad = Path(env["LOCALAPPDATA"]) / "BeCompareAsm"; lad.mkdir(parents=True, exist_ok=True)
    app_ini = lad / "settings.ini"
    kept = app_ini.read_bytes() if app_ini.exists() else None
    changed = work / "changed"; shutil.copytree(tree, changed)
    (changed / "a.txt").write_bytes(b"alpha, edited here\r\n"); (changed / "sub/only-here.txt").write_bytes(b"x")


    if app_ini.exists(): app_ini.unlink()
    app("folder compare with an FTPS side whose certificate is unknown ends with an error", ["folder", url, tree, "/exit"], 2)
    app_ini.write_text(f"[RemoteTrust]\n127.0.0.1:{s.port}={fp}\n", encoding="utf-16")
    app("folder compare: an FTPS side equal to the local folder", ["folder", url, tree, "/exit"], 0)
    app("folder compare: an FTPS side on the right, a subfolder", ["folder", tree / "sub", url + "sub", "/exit"], 0)
    app("folder compare: an FTPS side that differs", ["folder", url, changed, "/exit"], 1)
    app("folder compare: an FTPS folder that is not there is an error", ["folder", url + "nowhere", tree, "/exit"], 2)
    s.stop()
    # --- fetching ahead must not change an answer: a server that allows one connection only (the workers
    #     get none), and the setting that turns the workers off
    s = _Server(tree, work / "one.log", "--tls", "explicit", CERT, "--max-conn", "1")
    trust(s.port, fp)
    unit("tree", f"ftpes://127.0.0.1:{s.port}/", ini, tree, 1)
    assert any("refused" in l for l in s.lines()), s.lines()
    passed("an FTPS server that refuses further connections is read over the one it allows")
    s.stop()
    s = _Server(tree, work / "single.log", "--tls", "explicit", CERT, "--max-conn", "1")
    trust(s.port, fp, "[Remote]\nConnections=1\n")
    unit("tree", f"ftpes://127.0.0.1:{s.port}/", ini, tree, 1)
    assert not any("refused" in l for l in s.lines()), s.lines()
    passed("[Remote] Connections=1 opens no further connection")
    s.stop()
    # --- FTPS, implicit TLS
    s = _Server(tree, work / "ftps.log", "--tls", "implicit", CERT)
    trust(s.port, fp)
    unit("tree", f"ftps://127.0.0.1:{s.port}", ini, tree, 1)
    assert all("tls=1 reused=1" in l for l in s.lines()); s.stop()
    # --- FTPS, a server with only the old listing: times to the minute, a year for old files
    s = _Server(tree, work / "list.log", "--tls", "explicit", CERT, "--no-mlsd")
    trust(s.port, fp)
    unit("tree", f"ftpes://127.0.0.1:{s.port}/", ini, tree, 0)
    assert any(l.startswith("LIST") for l in s.lines()) and all("tls=1 reused=1" in l for l in s.lines())
    app_ini.write_text(f"[RemoteTrust]\n127.0.0.1:{s.port}={fp}\n", encoding="utf-16")
    app("folder compare: an FTPS side listed the old way", ["folder", f"ftpes://127.0.0.1:{s.port}/", tree, "/exit"], 0)
    s.stop()
    # --- a plain FTP server does not pass for an FTPS one
    s = _Server(tree, work / "plain.log")
    unit("open", f"ftpes://127.0.0.1:{s.port}/", ini, 1, "yes", "fail", 0)
    assert not s.lines(); passed("no login and no transfer happens when the server has no TLS")
    s.stop()
    if kept is None: app_ini.unlink()
    else: app_ini.write_bytes(kept)
    # --- SFTP packets against tools/manual/mini_sftpd.py: a server that answers in order and in full, and one
    #     that returns short reads and answers out of order (both are allowed; downloads keep many reads under way)
    mini = f'"{sys.executable}" "{ROOT / "tools/manual/mini_sftpd.py"}" "{tree}"'
    for name, more in [("in order", ""), ("short reads, answers out of order", " --short --shuffle"), ("a slow line", " --delay 15")]:
        unit("tree", "sftp://tester@sftp.invalid/", ini, tree, 1, e=dict(env, BC_SFTP_SERVER=mini + more))
        passed("SFTP listing and download against a server with " + name if more else "SFTP listing and download against a plain server")
    marker = work / "died"
    unit("tree", "sftp://tester@sftp.invalid/", ini, tree, 1, e=dict(env, BC_SFTP_SERVER=mini + f' --die-once "{marker}" 40'))
    assert marker.exists(); passed("an SFTP connection that breaks while several operations are under way is made again, once, and the tree is whole")
    ini.write_text("[Remote]\nConnections=1\n", encoding="utf-16")
    unit("tree", "sftp://tester@sftp.invalid/", ini, tree, 1, e=dict(env, BC_SFTP_SERVER=mini + " --short"))
    passed("SFTP with [Remote] Connections=1 (one operation at a time)")
    ini.write_text("[Options]\n", encoding="utf-16")
    left = [p for p in (Path(env["TEMP"]) / "BeCompareAsm").glob("*_rm*")] if (Path(env["TEMP"]) / "BeCompareAsm").exists() else []
    assert not left, left
    passed("files fetched ahead and their folder are gone when the connection is closed")
    # --- SFTP against the sftp-server of OpenSSH
    server = _sftp_server()
    if server:
        # This binary lives in usr/lib/ssh; its MSYS DLLs live in usr/bin.
        # A shell outside Git Bash need not have that directory on PATH.
        e = dict(env, BC_SFTP_SERVER=f'"{server}"',
                 PATH=str(server.parents[2] / "bin") + os.pathsep + env.get("PATH", ""))
        unit("tree", "sftp://tester@sftp.invalid" + _msys(tree), ini, tree, 1, e=e)
        app("folder compare: an SFTP side equal to the local folder", ["folder", "sftp://tester@sftp.invalid" + _msys(tree), tree, "/exit"], 0, e)
        app("folder compare: an SFTP side that differs", ["folder", changed, "sftp://tester@sftp.invalid" + _msys(tree), "/exit"], 1, e)
        app("folder compare: an SFTP folder that is not there is an error", ["folder", "sftp://tester@sftp.invalid" + _msys(tree / "nowhere"), tree, "/exit"], 2, e)
    else:
        print("SKIP SFTP listing and download: no sftp-server (Git for Windows) on this machine")
    # --- the questions of ssh (SSH_ASKPASS points at the application)
    def ask(prompt, mode, expected, out, **more):
        e = dict(env, BC_ASKPASS=mode, **more)
        r = subprocess.run([str(app_exe), prompt], env=e, capture_output=True, timeout=30, creationflags=subprocess.CREATE_NO_WINDOW)
        assert r.returncode == expected and r.stdout == out, (prompt, mode, r.returncode, r.stdout)
    ask("tester@host's password: ", "batch", 1, b"")
    passed("an unattended run answers no password question")
    ask("The authenticity of host 'h' can't be established. Are you sure you want to continue connecting (yes/no/[fingerprint])? ", "batch", 0, b"no\n")
    passed("an unattended run does not accept an unknown host key")
    k32 = ctypes.WinDLL("kernel32", use_last_error=True); k32.CreateEventW.restype = ctypes.c_void_p
    name = f"BeCompareAsmAskpassTest_{os.getpid()}"
    ev = k32.CreateEventW(None, True, False, name); assert ev
    pw = {"BC_ASKPASS_ONCE": name, "BC_ASKPASS_PW": "p@ss \uc554\ud638"}
    ask("tester@host's password: ", "batch", 0, "p@ss \uc554\ud638\n".encode("utf-8"), **pw)
    ask("tester@host's password: ", "batch", 1, b"", **pw)
    passed("the password of an sftp address answers one password question and no second one")
    ev2 = k32.CreateEventW(None, True, False, name + "b"); assert ev2
    ask("Enter passphrase for key 'id_ed25519': ", "batch", 1, b"", BC_ASKPASS_ONCE=name + "b", BC_ASKPASS_PW="secret")
    passed("the password of an address is not given out as a key passphrase")
    k32.CloseHandle(ctypes.c_void_p(ev)); k32.CloseHandle(ctypes.c_void_p(ev2))
    return total + extra, bool(server)
