#!/usr/bin/env python3
"""urllib.request.urlopen for the setup's downloads, with Windows' own curl behind it.

Windows fetches a missing root certificate the first time one of its own programs meets it. Python only reads the certificates that
are there, so on a new PC it can refuse github.com. Then System32's curl.exe, which checks the server through Windows, does that one
download. Every caller checks the SHA-256 of what it gets. Standard library only.
"""
import os
import subprocess
import tempfile
import urllib.error
import urllib.request


def certificate_refused(error):
    # Only the Windows downloader needs this. The offline Android compiler's
    # embedded Python omits _ssl, but its kit imports the shared setup tools.
    import ssl
    return isinstance(error, ssl.SSLCertVerificationError) or isinstance(getattr(error, "reason", None), ssl.SSLCertVerificationError)


def system_curl():
    """Windows' own curl.exe by its full path, None elsewhere or before Windows 10 1803."""
    path = os.path.join(os.environ.get("SystemRoot") or r"C:\Windows", "System32", "curl.exe")
    return path if os.name == "nt" and os.path.isfile(path) else None


def open_url(url, timeout=120):
    """The open answer (read(), .headers, a context manager), as urlopen gives it."""
    try:
        return urllib.request.urlopen(url, timeout=timeout)
    except OSError as e:
        curl = system_curl()
        if not curl or not url.startswith("https://") or not certificate_refused(e):
            raise
        print("[download] Python does not know this server's certificate; Windows' own curl downloads the file", flush=True)
        return _with_curl(curl, url, timeout, e)


def _with_curl(curl, url, timeout, error):
    f = tempfile.NamedTemporaryFile()  # gone when it is closed
    r = subprocess.run([curl, "-q", "-fsSL", "--proto", "=https", "--proto-redir", "=https", "--connect-timeout", str(int(timeout)), url],
                       stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.PIPE)
    if r.returncode != 0:
        f.close()
        raise urllib.error.URLError("%s; curl: %s" % (error, r.stderr.decode("utf-8", "replace").strip() or "exit code %d" % r.returncode))
    f.seek(0)
    f.headers = {"Content-Length": str(os.fstat(f.fileno()).st_size)}
    return f
