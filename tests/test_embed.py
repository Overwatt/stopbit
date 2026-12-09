"""tools/embed.py: a device's web page with the shared parts put in, gzipped into a C header.

Also checks the repo's own pages: both build, each takes the shared styles and signing code
once, their scripts parse (when node is installed), and the Manager's crypto.js still holds the
shared signing code word for word."""
import gzip, os, re, shutil, subprocess, sys, tempfile
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
sys.path.insert(0, os.path.join(ROOT, "tools"))
import embed

TOOL = os.path.join(ROOT, "tools", "embed.py")
PAGES = {"gateway": os.path.join(ROOT, "web", "index.html"),
         "cmm366a": os.path.join(ROOT, "cmm366a", "web", "index.html")}


def shared(d, **files):
    for name, text in files.items():
        with open(os.path.join(d, name.replace("_", ".")), "w") as f:
            f.write(text)


def refused(text, d):
    try:
        embed.expand(text, d)
    except SystemExit as e:
        return str(e)
    raise AssertionError("not refused: " + text)


def check_expand():
    with tempfile.TemporaryDirectory() as d:
        shared(d, base_css="a{color:red}\nb{color:blue}\n", logo_html="<svg/>\n", sign_js="const K=1;\n")
        page = "<style>\n/*@include base.css*/\ni{x:y}\n</style><p><!--@include logo.html--></p><script>/*@include sign.js*/go()</script>"
        want = "<style>\na{color:red}\nb{color:blue}\ni{x:y}\n</style><p><svg/></p><script>const K=1;go()</script>"
        assert embed.expand(page, d) == want
        assert embed.expand("<p>no marks</p> /* a comment */ <!-- one more -->", d) == "<p>no marks</p> /* a comment */ <!-- one more -->"
        # one part twice is fine: each mark gets the text
        assert embed.expand("/*@include sign.js*//*@include sign.js*/", d) == "const K=1;const K=1;"


def check_refusals():
    with tempfile.TemporaryDirectory() as d:
        shared(d, base_css="a{}\n", nest_css="/*@include base.css*/\n")
        assert "missing.css" in refused("/*@include missing.css*/", d)
        for name in ("../base.css", "sub/base.css", "/etc/passwd", "base", ".css", "base.css "):
            assert "name" in refused("/*@include %s*/" % name, d), name
            assert "name" in refused("<!--@include %s-->" % name, d), name
        assert "nest.css" in refused("/*@include nest.css*/", d)      # a part can't pull in another


def bytes_of(header):
    body = header.split("{", 1)[1].split("}", 1)[0]
    return bytes(int(x, 0) for x in body.replace("\n", " ").split(",") if x.strip())


def check_header():
    page = "<p>Hello</p>\n" * 40
    h = embed.header(page)
    z = bytes_of(h)
    assert gzip.decompress(z).decode() == page
    assert z[3] == 0 and z[4:8] == b"\0\0\0\0" and z[9] == 255      # no name, no time, no system: the same everywhere
    assert h == embed.header(page)
    assert "#define WEB_PAGE_LEN %du\n" % len(z) in h
    assert "static const uint8_t WEB_PAGE[WEB_PAGE_LEN]" in h
    tag = re.search(r'#define WEB_PAGE_TAG "\\"([0-9a-f]{16})\\""\n', h).group(1)
    assert tag != re.search(r'TAG "\\"([0-9a-f]{16})', embed.header(page + "x")).group(1)


def check_cli():
    with tempfile.TemporaryDirectory() as d:
        s = os.path.join(d, "shared"); os.mkdir(s)
        shared(s, base_css="a{}\n")
        p, h, o = os.path.join(d, "page.html"), os.path.join(d, "out", "web_page.h"), os.path.join(d, "page.out.html")
        with open(p, "w") as f:
            f.write("<style>/*@include base.css*/</style>")
        run = lambda *a: subprocess.run([sys.executable, "-I", TOOL, "--shared", s, *a], capture_output=True, text=True)
        r = run(p, h)                                     # makes the folder for the header
        assert r.returncode == 0 and "bytes gzipped" in r.stdout, r
        assert gzip.decompress(bytes_of(open(h).read())).decode() == "<style>a{}</style>"
        r = run("--page", p, o)
        assert r.returncode == 0 and open(o).read() == "<style>a{}</style>", r
        with open(p, "w") as f:
            f.write("<style>/*@include gone.css*/</style>")
        os.remove(h)
        r = run(p, h)
        assert r.returncode != 0 and "gone.css" in r.stderr and not os.path.exists(h), r
        assert run().returncode != 0 and run(p).returncode != 0


def check_pages():
    sdir = os.path.join(ROOT, "web", "shared")
    parts = sorted(os.listdir(sdir))
    used = set()
    sign = open(os.path.join(sdir, "sign.js")).read().rstrip("\n")
    for name, path in PAGES.items():
        raw = open(path, encoding="utf-8").read()
        marks = embed.names(raw)
        assert "base.css" in marks and "sign.js" in marks, (name, marks)
        used.update(marks)
        page = embed.expand(raw, sdir)
        assert not embed.names(page) and "@include" not in page, name
        assert page.count(sign) == 1, name                # the signing code, once
        assert page.count("--shell:#0d4a68") == 1, name   # the colours, once
        assert page.count("<style>") == 1 and page.count("</html>") == 1, name
        if shutil.which("node"):
            with tempfile.TemporaryDirectory() as d:
                for i, js in enumerate(re.findall(r"<script>(.*?)</script>", page, re.S)):
                    f = os.path.join(d, "%d.js" % i)
                    open(f, "w").write(js)
                    r = subprocess.run(["node", "--check", f], capture_output=True, text=True)
                    assert r.returncode == 0, (name, i, r.stderr)
    assert used == set(parts), ("a shared part no page uses, or the reverse", sorted(used), parts)
    # The Manager keeps its own copy of the signing code (it is served as files, not built).
    assert sign in open(os.path.join(ROOT, "manager", "web", "crypto.js")).read()


check_expand(); check_refusals(); check_header(); check_cli(); check_pages()
print("ok")
