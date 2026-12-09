#!/usr/bin/env python3
"""Render and check the LufsMaxx licence texts for the installer.

legal/EULA.md and legal/PRIVACY.md are the owner's words, copied byte for byte. This script turns
them into the HTML pages the macOS installer shows (licence page and Read Me page) and proves that
the pages say exactly what the markdown says. Python 3 standard library only; run it with
`python3 -I tools/legal_texts.py <command> ...`.

Commands:
  render <md>... --out <dir>         write <dir>/<STEM>.html for each markdown file
  check <md>... --html <dir>         prove that each <dir>/<STEM>.html has the markdown's words
  distribution <Distribution.xml>    add the licence page (EULA.html) and the Read Me page
                                     (PRIVACY.html) to a productbuild distribution file, in place
  check-pkg <expanded> --html <dir>  check an installer expanded with `pkgutil --expand`
  self-test                          built-in tests, the repository's legal texts and LICENSE

Exit codes: 0 all good, 1 a check failed (or the owner's text changed), 2 the input is not
supported or the command was used wrongly.
"""

import argparse
import contextlib
import hashlib
import html
import html.parser
import io
import re
import sys
import tempfile
import unicodedata
import xml.etree.ElementTree as ET
from pathlib import Path

# The owner's texts, keyed by file name. Change a hash only together with the owner's new text
# (extracted with sed -n from the owner's file, never retyped).
OWNER_SHA256 = {
    "EULA.md":    "b22d28b0118082411e784ed828d3870f525e8fb1efcd0e3ea2b3eefdefe49e81",
    "PRIVACY.md": "eb256606aa455b36c0f6cdba4458d1fad2442131a3eba49a774d2fe2d5ac95bb",
}

PKG_ID = "com.anymeans.lufsmaxx.pkg"
COMPONENT_NAME = "LufsMaxx-component.pkg"
LICENSE_PAGE = "EULA.html"
README_PAGE = "PRIVACY.html"
PAGES_XML = ('\n    <license file="EULA.html" mime-type="text/html"/>'
             '\n    <readme file="PRIVACY.html" mime-type="text/html"/>')

STYLE = ("body{font:13px -apple-system,Helvetica,sans-serif;margin:16px;color:#1d1d1f;"
         "background:#ffffff} h1{font-size:17px} h2{font-size:14px;margin-top:16px} "
         "@media (prefers-color-scheme: dark){body{color:#e8e8ea;background:#1e1e1e}}")

REPO = Path(__file__).resolve().parent.parent


class Unsupported(Exception):
    """The input is outside what this script handles (exit 2)."""


class CheckFailed(Exception):
    """A check found a difference (exit 1)."""


# ------------------------------------------------------------------------------------------------
# Markdown: a strict subset, so that the rendered page can only say what the file says.
#
# A line is "# " (h1, first line only), "## " (h2), "- " (list item), empty, or a one-line
# paragraph. Inline markup: only **bold** pairs. Anything else stops with exit 2.

FORBIDDEN_CHARS = {
    "`": "a backtick", "[": "'['", "]": "']'", "<": "'<'", ">": "'>'", "_": "'_'", "|": "'|'",
    "\\": "a backslash", "~": "'~'",
}


def _is_space(c):
    return c.isspace()


def _is_punct(c):
    # CommonMark: ASCII punctuation, plus the Unicode P (and, since 0.31, S) categories.
    return unicodedata.category(c)[0] in "PS"


def _check_chars(line, n):
    for c in line:
        if c in FORBIDDEN_CHARS:
            raise Unsupported("line %d: %s is not supported" % (n, FORBIDDEN_CHARS[c]))
        if c == "\t":
            raise Unsupported("line %d: a tab is not supported" % n)
        if c == "\r":
            raise Unsupported("line %d: a carriage return (CR) is not supported" % n)
        if unicodedata.category(c)[0] == "C" or unicodedata.category(c) in ("Zl", "Zp"):
            raise Unsupported("line %d: the invisible character U+%04X is not supported" % (n, ord(c)))
    if re.search(r"&(#[0-9]+|#[xX][0-9a-fA-F]+|[A-Za-z][A-Za-z0-9]*);", line):
        raise Unsupported("line %d: an HTML entity is not supported" % n)


def _parse_inline(s, n):
    """Return [(bold, text), ...] for one line's text. Only well-formed **bold** pairs."""
    segments = []
    buf = []
    bold = False
    i = 0
    while i < len(s):
        if s[i] != "*":
            buf.append(s[i])
            i += 1
            continue
        j = i
        while j < len(s) and s[j] == "*":
            j += 1
        if j - i != 2:
            raise Unsupported("line %d: '%s' is not supported (only **bold** pairs)" % (n, "*" * (j - i)))
        before = s[i - 1] if i > 0 else " "
        after = s[j] if j < len(s) else " "
        if not bold:
            # left-flanking delimiter run (CommonMark)
            ok = not _is_space(after) and (not _is_punct(after) or _is_space(before) or _is_punct(before))
            if not ok:
                raise Unsupported("line %d: '**' here would not start bold text" % n)
        else:
            ok = not _is_space(before) and (not _is_punct(before) or _is_space(after) or _is_punct(after))
            if not ok:
                raise Unsupported("line %d: '**' here would not end bold text" % n)
        if buf:
            segments.append((bold, "".join(buf)))
            buf = []
        elif bold:
            raise Unsupported("line %d: empty bold text" % n)
        bold = not bold
        i = j
    if bold:
        raise Unsupported("line %d: '**' is not closed" % n)
    if buf:
        segments.append((bold, "".join(buf)))
    return segments


def _block_text(text, n, what):
    if not text:
        raise Unsupported("line %d: empty %s" % (n, what))
    if text[0] == " ":
        raise Unsupported("line %d: more than one space after the %s marker" % (n, what))
    if re.match(r"(#|>|[-+*](\s|$)|[0-9]+[.)](\s|$))", text):
        raise Unsupported("line %d: a %s may not start with another block marker" % (n, what))
    return _parse_inline(text, n)


def parse_markdown(text):
    """Return a list of blocks: ("h1"|"h2"|"p", segments) or ("ul", [segments, ...])."""
    if text.startswith("﻿"):
        raise Unsupported("line 1: a byte order mark is not supported")
    if "\r" in text:
        raise Unsupported("line %d: a carriage return (CR) is not supported" % (text[:text.index("\r")].count("\n") + 1))
    if not text:
        raise Unsupported("line 1: the file is empty")
    if not text.endswith("\n"):
        raise Unsupported("line %d: the final newline is missing" % (text.count("\n") + 1))
    lines = text[:-1].split("\n")
    blocks = []
    prev = "empty"   # kind of the previous line: empty, h, p, li
    for n, line in enumerate(lines, start=1):
        if line == "":
            prev = "empty"
            continue
        _check_chars(line, n)
        if line[0] == " ":
            raise Unsupported("line %d: a leading space is not supported" % n)
        if line[-1] == " ":
            raise Unsupported("line %d: a trailing space is not supported" % n)
        if line.startswith("#"):
            if line.startswith("# ") and n == 1:
                tag, body = "h1", line[2:]
            elif line.startswith("## "):
                tag, body = "h2", line[3:]
            else:
                raise Unsupported("line %d: only '# ' on the first line and '## ' headings are supported" % n)
            if body.endswith("#"):
                raise Unsupported("line %d: a heading may not end with '#'" % n)
            blocks.append((tag, _block_text(body, n, "heading")))
            prev = "h"
            continue
        if n == 1:
            raise Unsupported("line 1: the file must start with '# ' and its title")
        if re.fullmatch(r"([-*_=]\s*){3,}", line) or re.fullmatch(r"=+", line):
            raise Unsupported("line %d: a rule or heading underline is not supported" % n)
        if re.match(r"[0-9]+[.)](\s|$)", line):
            raise Unsupported("line %d: a numbered list is not supported" % n)
        if re.match(r"[+*](\s|$)", line) or line == "-":
            raise Unsupported("line %d: only '- ' list items are supported" % n)
        if line.startswith("- "):
            item = _block_text(line[2:], n, "list item")
            if prev == "li":
                blocks[-1][1].append(item)
            else:
                blocks.append(("ul", [item]))
            prev = "li"
            continue
        if prev == "p":
            raise Unsupported("line %d: two paragraph lines in a row (leave an empty line between them)" % n)
        if prev == "li":
            raise Unsupported("line %d: a paragraph line right after a list item would join the item" % n)
        blocks.append(("p", _block_text(line, n, "paragraph")))
        prev = "p"
    if not blocks or blocks[0][0] != "h1":
        raise Unsupported("line 1: the file must start with '# ' and its title")
    return blocks


def _esc(s):
    return s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;").replace('"', "&quot;")


def _inline_html(segments):
    return "".join("<strong>%s</strong>" % _esc(t) if b else _esc(t) for b, t in segments)


def _plain(segments):
    return "".join(t for _, t in segments)


def render_html(text):
    blocks = parse_markdown(text)
    out = [
        "<!DOCTYPE html>",
        '<html lang="en">',
        "<head>",
        '<meta charset="utf-8">',
        "<title>%s</title>" % _esc(_plain(blocks[0][1])),
        "<style>%s</style>" % STYLE,
        "</head>",
        "<body>",
    ]
    for tag, content in blocks:
        if tag == "ul":
            out.append("<ul>")
            out.extend("<li>%s</li>" % _inline_html(item) for item in content)
            out.append("</ul>")
        else:
            out.append("<%s>%s</%s>" % (tag, _inline_html(content), tag))
    out += ["</body>", "</html>"]
    return "\n".join(out) + "\n"


def read_markdown(path, verify_owner=True):
    data = Path(path).read_bytes()
    if verify_owner:
        name = Path(path).name
        if name not in OWNER_SHA256:
            raise Unsupported("%s: not one of the owner's texts (%s)" % (path, ", ".join(sorted(OWNER_SHA256))))
        if hashlib.sha256(data).hexdigest() != OWNER_SHA256[name]:
            raise CheckFailed("%s: owner text changed; update the hash only with the owner's new text" % path)
    try:
        return data.decode("utf-8")
    except UnicodeDecodeError as e:
        raise Unsupported("%s: not UTF-8 (%s)" % (path, e))


def _prefixed(path, fn, *args):
    try:
        return fn(*args)
    except Unsupported as e:
        raise Unsupported("%s: %s" % (path, e))


def render_file(md, out_dir, verify_owner=True):
    text = read_markdown(md, verify_owner)
    page = _prefixed(md, render_html, text)
    out_dir = Path(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    target = out_dir / (Path(md).stem + ".html")
    target.write_bytes(page.encode("utf-8"))
    return target


# ------------------------------------------------------------------------------------------------
# check: read the HTML back with html.parser and compare it with the markdown's words.

ALLOWED_TAGS = {"html", "head", "meta", "title", "style", "body", "h1", "h2", "p", "ul", "li", "strong"}
ALLOWED_ATTRS = {"html": [("lang", "en")], "meta": [("charset", "utf-8")]}
PARENTS = {
    "html": {None}, "head": {"html"}, "body": {"html"}, "meta": {"head"}, "title": {"head"},
    "style": {"head"}, "h1": {"body"}, "h2": {"body"}, "p": {"body"}, "ul": {"body"},
    "li": {"ul"}, "strong": {"h1", "h2", "p", "li"},
}
TEXT_TAGS = {"h1", "h2", "p", "li"}


class _PageReader(html.parser.HTMLParser):
    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.stack = []
        self.blocks = []       # [tag, text, [strong texts], list index or None]
        self.title = None
        self.style = None
        self.doctype = 0
        self.lists = 0
        self.problems = []

    def _bad(self, what):
        self.problems.append("%s (line %d)" % (what, self.getpos()[0]))

    def handle_decl(self, decl):
        if decl.lower() == "doctype html" and not self.stack and not self.doctype:
            self.doctype += 1
        else:
            self._bad("unexpected declaration <!%s>" % decl)

    def handle_comment(self, data):
        self._bad("a comment")

    def handle_pi(self, data):
        self._bad("a processing instruction")

    def unknown_decl(self, data):
        self._bad("an unknown declaration")

    def handle_startendtag(self, tag, attrs):
        self._bad("a self-closing tag <%s/>" % tag)

    def handle_starttag(self, tag, attrs):
        if tag not in ALLOWED_TAGS:
            self._bad("tag <%s> is not allowed" % tag)
            return
        if attrs != ALLOWED_ATTRS.get(tag, []):
            self._bad("attributes %r on <%s> are not allowed" % (attrs, tag))
        parent = self.stack[-1] if self.stack else None
        if parent not in PARENTS[tag]:
            self._bad("<%s> inside <%s>" % (tag, parent))
        if tag == "meta":
            return    # void element
        self.stack.append(tag)
        if tag in TEXT_TAGS:
            self.blocks.append([tag, "", [], self.lists if tag == "li" else None])
        elif tag == "ul":
            self.lists += 1
        elif tag == "strong":
            if self.blocks:
                self.blocks[-1][2].append("")
        elif tag in ("title", "style"):
            if getattr(self, tag) is not None:
                self._bad("a second <%s>" % tag)
            else:
                setattr(self, tag, "")

    def handle_endtag(self, tag):
        if not self.stack or self.stack[-1] != tag:
            self._bad("</%s> does not close the open tag" % tag)
            return
        self.stack.pop()

    def handle_data(self, data):
        top = self.stack[-1] if self.stack else None
        if top in TEXT_TAGS or top == "strong":
            if not self.blocks:
                self._bad("text outside a block")
                return
            self.blocks[-1][1] += data
            if top == "strong":
                self.blocks[-1][2][-1] += data
        elif top == "title":
            self.title += data
        elif top == "style":
            self.style += data
        elif data.strip():
            self._bad("text %r outside a heading, paragraph or list item" % data.strip()[:40])


def _expected_blocks(text):
    """The markdown's words, derived line by line (independently of parse_markdown)."""
    expected = []
    lists = 0
    prev_li = False
    for line in text.split("\n"):
        if not line:
            prev_li = False
            continue
        if line.startswith("## "):
            tag, body = "h2", line[3:]
        elif line.startswith("# "):
            tag, body = "h1", line[2:]
        elif line.startswith("- "):
            tag, body = "li", line[2:]
        else:
            tag, body = "p", line
        index = None
        if tag == "li":
            if not prev_li:
                lists += 1
            index = lists
        prev_li = tag == "li"
        expected.append([tag, body.replace("**", ""), re.findall(r"\*\*(.+?)\*\*", body), index])
    return expected


def check_page(md_text, page_text, label):
    parse_markdown(md_text)   # the markdown must be inside the supported subset
    reader = _PageReader()
    reader.feed(page_text)
    reader.close()
    if reader.problems:
        raise CheckFailed("%s: %s" % (label, reader.problems[0]))
    if reader.stack:
        raise CheckFailed("%s: <%s> is never closed" % (label, reader.stack[-1]))
    if reader.doctype != 1:
        raise CheckFailed("%s: missing <!DOCTYPE html>" % label)
    if reader.style != STYLE:
        raise CheckFailed("%s: the <style> is not the expected one" % label)
    expected = _expected_blocks(md_text)
    got = reader.blocks
    for i in range(max(len(expected), len(got))):
        e = expected[i] if i < len(expected) else None
        g = got[i] if i < len(got) else None
        if e != g:
            raise CheckFailed("%s: block %d differs:\n  markdown: %r\n  page:     %r" % (label, i + 1, e, g))
    if reader.title != expected[0][1]:
        raise CheckFailed("%s: <title> %r is not the h1 text %r" % (label, reader.title, expected[0][1]))
    return len(got)


def check_file(md, html_dir, verify_owner=True):
    text = read_markdown(md, verify_owner)
    page_path = Path(html_dir) / (Path(md).stem + ".html")
    if not page_path.is_file():
        raise CheckFailed("%s: missing" % page_path)
    try:
        page = page_path.read_bytes().decode("utf-8")
    except UnicodeDecodeError:
        raise CheckFailed("%s: not UTF-8" % page_path)
    try:
        return check_page(text, page, str(page_path))
    except Unsupported as e:
        raise Unsupported("%s: %s" % (md, e))


# ------------------------------------------------------------------------------------------------
# The installer's distribution file.

def _parse_xml(data, label, error):
    if re.search(rb"<!(DOCTYPE|ENTITY)", data):
        raise error("%s: DOCTYPE and ENTITY declarations are not supported" % label)
    m = re.match(rb'<\?xml[^>]*encoding="([^"]+)"', data)
    if m and m.group(1).lower() not in (b"utf-8", b"utf8"):
        raise error("%s: encoding %s is not supported" % (label, m.group(1).decode("ascii", "replace")))
    try:
        return ET.fromstring(data)
    except ET.ParseError as e:
        raise error("%s: not well-formed XML (%s)" % (label, e))


def component_problem(root):
    """The one pkg-ref with our id that names a file must name LufsMaxx-component.pkg.

    Distribution files hold several pkg-ref elements with the same id: an empty one at the top
    (in a finished product archive it may hold a bundle-version child), one inside <choice>, and
    one whose text is the component's file name (with a leading '#' in a finished archive)."""
    named = []
    for el in root.iter("pkg-ref"):
        if el.get("id") != PKG_ID:
            continue
        text = ((el.text or "") + "".join(child.tail or "" for child in el)).strip()
        if text:
            named.append(text)
    if len(named) != 1:
        return "expected exactly one pkg-ref with id %s that names a file, found %d" % (PKG_ID, len(named))
    name = named[0][1:] if named[0].startswith("#") else named[0]
    if name != COMPONENT_NAME:
        return "the pkg-ref names %r, expected %r" % (named[0], COMPONENT_NAME)
    return None


def add_pages(data, label="Distribution"):
    """Insert the licence and Read Me pages right after the <installer-gui-script> start tag."""
    root = _parse_xml(data, label, Unsupported)
    if root.tag != "installer-gui-script":
        raise Unsupported("%s: the root element is <%s>, not <installer-gui-script>" % (label, root.tag))
    if root.find(".//license") is not None or root.find(".//readme") is not None:
        raise Unsupported("%s: already has a license or readme element" % label)
    problem = component_problem(root)
    if problem:
        raise Unsupported("%s: %s" % (label, problem))
    text = data.decode("utf-8")
    m = re.search(r"<installer-gui-script\b[^>]*>", text)
    if not m or m.group(0).endswith("/>") or "<!--" in text[:m.start()]:
        raise Unsupported("%s: no plain <installer-gui-script> start tag found" % label)
    new = (text[:m.end()] + PAGES_XML + text[m.end():]).encode("utf-8")
    again = _parse_xml(new, label + " (with the pages)", Unsupported)
    pages = [(el.tag, el.attrib) for el in again if el.tag in ("license", "readme")]
    if pages != [("license", {"file": LICENSE_PAGE, "mime-type": "text/html"}),
                 ("readme", {"file": README_PAGE, "mime-type": "text/html"})]:
        raise Unsupported("%s: the pages did not land as children of the root" % label)
    return new


def distribution_file(path):
    path = Path(path)
    if not path.is_file():
        raise Unsupported("%s: missing" % path)
    new = add_pages(path.read_bytes(), str(path))
    path.write_bytes(new)


def check_pkg(expanded, html_dir):
    expanded, html_dir = Path(expanded), Path(html_dir)
    dist = expanded / "Distribution"
    if not dist.is_file():
        raise CheckFailed("%s: missing" % dist)
    root = _parse_xml(dist.read_bytes(), str(dist), CheckFailed)
    if root.tag != "installer-gui-script":
        raise CheckFailed("%s: the root element is <%s>" % (dist, root.tag))
    for tag, name in (("license", LICENSE_PAGE), ("readme", README_PAGE)):
        found = list(root.iter(tag))
        if len(found) != 1 or found[0].get("file") != name:
            raise CheckFailed("%s: expected one <%s file=\"%s\">, found %s"
                              % (dist, tag, name, [el.attrib for el in found]))
        packed = expanded / "Resources" / name
        if not packed.is_file():
            raise CheckFailed("%s: missing" % packed)
        source = html_dir / name
        if not source.is_file():
            raise CheckFailed("%s: missing" % source)
        if packed.read_bytes() != source.read_bytes():
            raise CheckFailed("%s differs from %s" % (packed, source))
    problem = component_problem(root)
    if problem:
        raise CheckFailed("%s: %s" % (dist, problem))
    if not (expanded / COMPONENT_NAME).exists():
        raise CheckFailed("%s: missing" % (expanded / COMPONENT_NAME))


# ------------------------------------------------------------------------------------------------
# self-test

SAMPLE_MD = (
    "# Sample — Crème & \"Co\"\n"
    "\n"
    "A paragraph with **bold words** and a 'quote'.\n"
    "\n"
    "## A section\n"
    "\n"
    "**A label:**\n"
    "- First item.\n"
    "- **Bold** start, then text.\n"
    "\n"
    "- A second list.\n"
    "\n"
    "Last line: support@anymeansaudio.com\n"
)

SAMPLE_BODY = (
    "<body>\n"
    "<h1>Sample — Crème &amp; &quot;Co&quot;</h1>\n"
    "<p>A paragraph with <strong>bold words</strong> and a 'quote'.</p>\n"
    "<h2>A section</h2>\n"
    "<p><strong>A label:</strong></p>\n"
    "<ul>\n"
    "<li>First item.</li>\n"
    "<li><strong>Bold</strong> start, then text.</li>\n"
    "</ul>\n"
    "<ul>\n"
    "<li>A second list.</li>\n"
    "</ul>\n"
    "<p>Last line: support@anymeansaudio.com</p>\n"
    "</body>\n"
    "</html>\n"
)

FORBIDDEN_SAMPLES = {
    "h3": "### Three\n",
    "quote": "> quoted\n",
    "table": "a | b\n",
    "backtick": "some `code`\n",
    "link": "[a link](https://example.invalid)\n",
    "closing bracket": "a ] b\n",
    "html": "an <b>html</b> tag\n",
    "underscore": "snake_case\n",
    "lone star": "a * star\n",
    "triple star": "***strong***\n",
    "numbered list": "1. first\n",
    "numbered list )": "2) second\n",
    "leading space": " indented\n",
    "tab": "a\ttab\n",
    "CR": "a line\r\n",
    "two paragraph lines": "one line\nanother line\n",
    "paragraph after item": "- item\nmore text\n",
    "second h1": "# Again\n",
    "heading without space": "#Title\n",
    "plus list": "+ item\n",
    "star list": "* item\n",
    "rule": "---\n",
    "underline": "===\n",
    "unclosed bold": "**open\n",
    "bold with inner space": "** spaced**\n",
    "bold not closing": "**a **b\n",
    "empty bold": "a **** b\n",
    "trailing space": "trailing \n",
    "entity": "&amp; entity\n",
    "backslash": "back\\slash\n",
    "tilde": "~~struck~~\n",
    "empty item": "-\n",
    "nested item": "- - nested\n",
    "zero-width space": "zero​width\n",
    "line separator": "one two\n",
    "heading closing hashes": "## Heading ##\n",
}


def _run(argv):
    """Run main() quietly; return (exit code, stderr text)."""
    err = io.StringIO()
    with contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
        code = main(argv)
    return code, err.getvalue()


SYNTH_XML = """<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="1">
    <pkg-ref id="com.anymeans.lufsmaxx.pkg"/>
    <options customize="never" require-scripts="false" hostArchitectures="x86_64,arm64"/>
    <choices-outline>
        <line choice="default">
            <line choice="com.anymeans.lufsmaxx.pkg"/>
        </line>
    </choices-outline>
    <choice id="default"/>
    <choice id="com.anymeans.lufsmaxx.pkg" visible="false">
        <pkg-ref id="com.anymeans.lufsmaxx.pkg"/>
    </choice>
    <pkg-ref id="com.anymeans.lufsmaxx.pkg" version="0.10.1" onConclusion="none">LufsMaxx-component.pkg</pkg-ref>
</installer-gui-script>
"""

SYNTH_WITH_PAGES = """<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="1">
    <license file="EULA.html" mime-type="text/html"/>
    <readme file="PRIVACY.html" mime-type="text/html"/>
    <pkg-ref id="com.anymeans.lufsmaxx.pkg"/>
    <options customize="never" require-scripts="false" hostArchitectures="x86_64,arm64"/>
    <choices-outline>
        <line choice="default">
            <line choice="com.anymeans.lufsmaxx.pkg"/>
        </line>
    </choices-outline>
    <choice id="default"/>
    <choice id="com.anymeans.lufsmaxx.pkg" visible="false">
        <pkg-ref id="com.anymeans.lufsmaxx.pkg"/>
    </choice>
    <pkg-ref id="com.anymeans.lufsmaxx.pkg" version="0.10.1" onConclusion="none">LufsMaxx-component.pkg</pkg-ref>
</installer-gui-script>
"""

EXPANDED_XML = """<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="1">
    <license file="EULA.html" mime-type="text/html"/>
    <readme file="PRIVACY.html" mime-type="text/html"/>
    <pkg-ref id="com.anymeans.lufsmaxx.pkg">
        <bundle-version>
            <bundle CFBundleShortVersionString="0.10.1" CFBundleVersion="0.10.1" id="com.anymeans.lufsmaxx" path="Library/Audio/Plug-Ins/VST3/LufsMaxx.vst3"/>
        </bundle-version>
    </pkg-ref>
    <options customize="never" require-scripts="false" hostArchitectures="x86_64,arm64"/>
    <choices-outline>
        <line choice="default">
            <line choice="com.anymeans.lufsmaxx.pkg"/>
        </line>
    </choices-outline>
    <choice id="default"/>
    <choice id="com.anymeans.lufsmaxx.pkg" visible="false">
        <pkg-ref id="com.anymeans.lufsmaxx.pkg"/>
    </choice>
    <pkg-ref id="com.anymeans.lufsmaxx.pkg" version="0.10.1" onConclusion="none" installKBytes="20480">#LufsMaxx-component.pkg</pkg-ref>
</installer-gui-script>
"""

NAMED_REF = '<pkg-ref id="com.anymeans.lufsmaxx.pkg" version="0.10.1" onConclusion="none">LufsMaxx-component.pkg</pkg-ref>'
NAMED_REF_EXPANDED = ('<pkg-ref id="com.anymeans.lufsmaxx.pkg" version="0.10.1" onConclusion="none" '
                      'installKBytes="20480">#LufsMaxx-component.pkg</pkg-ref>')


def self_test():
    results = []

    def expect(name, condition, detail=""):
        results.append((name, bool(condition), detail))

    def raises(fn, kind):
        try:
            fn()
        except kind:
            return True
        except Exception:
            return False
        return False

    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)

        # 1. The sample with every allowed construct renders to the exact page and checks.
        page = render_html(SAMPLE_MD)
        expect("render: sample gives the expected body", page.endswith(SAMPLE_BODY), page)
        expect("render: deterministic", render_html(SAMPLE_MD) == page)
        expect("render: no script, link or external resource",
               not re.search(r"<script|<link|<a |<img|src=|href=|url\(|@import", page))
        expect("render: title is the h1 text",
               "<title>Sample — Crème &amp; &quot;Co&quot;</title>" in page)
        try:
            blocks = check_page(SAMPLE_MD, page, "sample")
            expect("check: sample passes", blocks == 8, "blocks %d" % blocks)
        except Exception as e:
            expect("check: sample passes", False, str(e))

        # 2. Every construct outside the subset stops with exit 2.
        for name, body in FORBIDDEN_SAMPLES.items():
            doc = "# Title\n\n" + body
            expect("render refuses: %s" % name, raises(lambda d=doc: render_html(d), Unsupported))
        expect("render refuses: missing final newline", raises(lambda: render_html("# Title\n\nText"), Unsupported))
        expect("render refuses: no title line", raises(lambda: render_html("Text\n"), Unsupported))
        expect("render refuses: empty file", raises(lambda: render_html(""), Unsupported))
        expect("render refuses: byte order mark", raises(lambda: render_html("﻿# T\n"), Unsupported))

        # 3. check notices every kind of change to the page.
        changes = {
            "a changed word": page.replace("First item.", "First item!"),
            "a dropped block": page.replace("<h2>A section</h2>\n", ""),
            "a moved block": page.replace("<h2>A section</h2>\n<p><strong>A label:</strong></p>",
                                          "<p><strong>A label:</strong></p>\n<h2>A section</h2>"),
            "an added block": page.replace("</body>", "<p>Extra.</p>\n</body>"),
            "a link": page.replace("First item.", '<a href="https://example.invalid">First item.</a>'),
            "a script": page.replace("</head>", "<script>alert(1)</script>\n</head>"),
            "an attribute": page.replace("<h2>", '<h2 style="display:none">'),
            "a comment": page.replace("</body>", "<!-- note -->\n</body>"),
            "stray text": page.replace("<ul>\n<li>First", "<ul>\nstray<li>First"),
            "a changed title": page.replace("<title>Sample", "<title>Other"),
            "a changed style": page.replace("margin:16px", "margin:0"),
            "lost bold": page.replace("<strong>bold words</strong>", "bold words"),
            "an entity for a space": page.replace("bold words", "bold&nbsp;words"),
            "items merged into one list": page.replace("</ul>\n<ul>\n", ""),
        }
        for name, changed in changes.items():
            expect("check catches %s" % name, raises(lambda c=changed: check_page(SAMPLE_MD, c, "x"), CheckFailed))

        # 4. The owner's texts: the hashes match, and any change is caught (exit 1).
        legal = REPO / "legal"
        out = tmp / "html"
        for name in sorted(OWNER_SHA256):
            md = legal / name
            code, err = _run(["render", str(md), "--out", str(out)])
            expect("owner text %s renders" % name, code == 0, err)
            code, err = _run(["check", str(md), "--html", str(out)])
            expect("owner text %s checks" % name, code == 0, err)
            data = md.read_bytes() if md.is_file() else b""
            variants = {
                "one byte added": data + b" ",
                "final newline dropped": data[:-1],
                "CRLF line endings": data.replace(b"\n", b"\r\n"),
                "one word changed": data.replace(b"AnyMeans", b"AnyMeens", 1),
            }
            for vname, vdata in variants.items():
                d = tmp / ("changed-" + vname.replace(" ", "-"))
                d.mkdir(exist_ok=True)
                (d / name).write_bytes(vdata)
                code, err = _run(["render", str(d / name), "--out", str(tmp / "unused")])
                expect("owner text %s: %s is caught by render" % (name, vname),
                       code == 1 and "owner text changed; update the hash only with the owner's new text" in err, err)
                code, err = _run(["check", str(d / name), "--html", str(out)])
                expect("owner text %s: %s is caught by check" % (name, vname), code == 1, err)
        (tmp / "OTHER.md").write_text("# Other\n", encoding="utf-8")
        code, err = _run(["render", str(tmp / "OTHER.md"), "--out", str(tmp / "unused")])
        expect("render refuses a file that is not an owner text", code == 2, err)

        # 5. distribution: exact text on the synthesize-shaped sample; refusals change nothing.
        try:
            new = add_pages(SYNTH_XML.encode("utf-8"))
            expect("distribution: exact result", new.decode("utf-8") == SYNTH_WITH_PAGES, new.decode("utf-8"))
            ET.fromstring(new)
            expect("distribution: result parses", True)
        except Exception as e:
            expect("distribution: exact result", False, str(e))
        dist = tmp / "Distribution.xml"
        dist.write_text(SYNTH_XML, encoding="utf-8")
        code, err = _run(["distribution", str(dist)])
        expect("distribution (command) writes the file", code == 0 and dist.read_text(encoding="utf-8") == SYNTH_WITH_PAGES, err)
        code, err = _run(["distribution", str(dist)])
        expect("distribution refuses a file that has the pages", code == 2 and dist.read_text(encoding="utf-8") == SYNTH_WITH_PAGES, err)
        bad_inputs = {
            "another root": SYNTH_XML.replace("installer-gui-script", "installer-script"),
            "two named pkg-refs": SYNTH_XML.replace(NAMED_REF, NAMED_REF + "\n    " + NAMED_REF),
            "no named pkg-ref": SYNTH_XML.replace(NAMED_REF, '<pkg-ref id="com.anymeans.lufsmaxx.pkg"/>'),
            "another component": SYNTH_XML.replace(">LufsMaxx-component.pkg<", ">Other.pkg<"),
            "a readme already": SYNTH_XML.replace('<pkg-ref id="com.anymeans.lufsmaxx.pkg"/>\n    <options',
                                                  '<readme file="R.html"/>\n    <pkg-ref id="com.anymeans.lufsmaxx.pkg"/>\n    <options'),
            "not well-formed": SYNTH_XML.replace("</choices-outline>", ""),
            "a DOCTYPE": SYNTH_XML.replace("<installer-gui-script", "<!DOCTYPE x>\n<installer-gui-script", 1),
        }
        for name, text in bad_inputs.items():
            dist.write_text(text, encoding="utf-8")
            code, err = _run(["distribution", str(dist)])
            expect("distribution refuses %s (file unchanged)" % name,
                   code == 2 and dist.read_text(encoding="utf-8") == text, err)

        # 6. check-pkg on a fake expanded installer.
        def fake_pkg(name, xml=EXPANDED_XML, pages=(LICENSE_PAGE, README_PAGE), component=True, page_bytes=None):
            root = tmp / ("pkg-" + name)
            (root / "Resources").mkdir(parents=True)
            (root / "Distribution").write_text(xml, encoding="utf-8")
            for p in pages:
                rendered = out / p
                (root / "Resources" / p).write_bytes(
                    page_bytes or (rendered.read_bytes() if rendered.is_file() else b"not rendered"))
            if component:
                (root / COMPONENT_NAME).mkdir()
            return root

        cases = {
            "a good installer": (fake_pkg("good"), 0),
            "EULA.html missing": (fake_pkg("noeula", pages=(README_PAGE,)), 1),
            "a changed EULA.html": (fake_pkg("changed", page_bytes=b"<p>other</p>\n"), 1),
            "a second named pkg-ref": (fake_pkg("tworefs", xml=EXPANDED_XML.replace(
                NAMED_REF_EXPANDED, NAMED_REF_EXPANDED + "\n    " + NAMED_REF_EXPANDED)), 1),
            "the name #Other.pkg": (fake_pkg("other", xml=EXPANDED_XML.replace(
                "#LufsMaxx-component.pkg", "#Other.pkg")), 1),
            "no license element": (fake_pkg("nolicense", xml=EXPANDED_XML.replace(
                '    <license file="EULA.html" mime-type="text/html"/>\n', "")), 1),
            "no readme element": (fake_pkg("noreadme", xml=EXPANDED_XML.replace(
                '    <readme file="PRIVACY.html" mime-type="text/html"/>\n', "")), 1),
            "a licence page with another name": (fake_pkg("othername", xml=EXPANDED_XML.replace(
                'file="EULA.html"', 'file="LICENSE.html"')), 1),
            "no component": (fake_pkg("nocomponent", component=False), 1),
        }
        for name, (root, want) in cases.items():
            code, err = _run(["check-pkg", str(root), "--html", str(out)])
            expect("check-pkg: %s gives exit %d" % (name, want), code == want, err)

    # 7. LICENSE: proprietary, and the files it names exist.
    lic_path = REPO / "LICENSE"
    lic = lic_path.read_text(encoding="utf-8") if lic_path.is_file() else ""
    expect("LICENSE exists", lic_path.is_file())
    for ref in ("legal/EULA.md", "legal/THIRD-PARTY-NOTICES.txt"):
        expect("LICENSE names %s" % ref, ref in lic.replace("\n", " "))
        expect("%s exists" % ref, (REPO / ref).is_file())
    expect("LICENSE says AnyMeans Audio, all rights reserved",
           "AnyMeans Audio. All rights reserved." in lic)
    for phrase in ("GNU", "General Public License", "MIT License", "Apache License",
                   "Permission is hereby granted", "Redistribution and use"):
        expect("LICENSE has no open-source licence text (%s)" % phrase, phrase not in lic)
    notices_path = REPO / "legal" / "THIRD-PARTY-NOTICES.txt"
    notices = notices_path.read_bytes().decode("utf-8", "replace") if notices_path.is_file() else ""
    for entry in ("=== JUCE ===\nJUCE 9.0.6, Copyright (c) Raw Material Software Limited, https://juce.com\n",
                  "=== Monocypher ===", "=== Space Grotesk (font) ===", "=== DM Mono (font) ===",
                  "VST is a trademark of Steinberg Media Technologies GmbH."):
        expect("THIRD-PARTY-NOTICES.txt has %r" % entry.split("\n")[0], entry in notices)

    failed = [r for r in results if not r[1]]
    for name, ok, detail in results:
        if not ok:
            print("FAIL %s" % name)
            if detail:
                print("     " + detail.strip().replace("\n", "\n     ")[:2000])
    print("self-test: %d of %d checks passed" % (len(results) - len(failed), len(results)))
    return 1 if failed else 0


# ------------------------------------------------------------------------------------------------

def main(argv=None):
    parser = argparse.ArgumentParser(prog="legal_texts.py", description=__doc__.split("\n\n")[0])
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("render", help="write <out>/<STEM>.html for each markdown file")
    p.add_argument("markdown", nargs="+")
    p.add_argument("--out", required=True)
    p = sub.add_parser("check", help="check <html>/<STEM>.html against each markdown file")
    p.add_argument("markdown", nargs="+")
    p.add_argument("--html", required=True)
    p = sub.add_parser("distribution", help="add the licence and Read Me pages to a distribution file")
    p.add_argument("distribution")
    p = sub.add_parser("check-pkg", help="check an installer expanded with pkgutil --expand")
    p.add_argument("expanded")
    p.add_argument("--html", required=True)
    sub.add_parser("self-test", help="run the built-in tests")
    args = parser.parse_args(argv)

    try:
        if args.command == "render":
            for md in args.markdown:
                target = render_file(md, args.out)
                print("rendered %s -> %s" % (md, target))
        elif args.command == "check":
            for md in args.markdown:
                n = check_file(md, args.html)
                print("checked %s: %d blocks, same words as %s" % (Path(args.html) / (Path(md).stem + ".html"), n, md))
        elif args.command == "distribution":
            distribution_file(args.distribution)
            print("added %s (licence page) and %s (Read Me page) to %s" % (LICENSE_PAGE, README_PAGE, args.distribution))
        elif args.command == "check-pkg":
            check_pkg(args.expanded, args.html)
            print("checked %s: licence page %s, Read Me page %s, component %s"
                  % (args.expanded, LICENSE_PAGE, README_PAGE, COMPONENT_NAME))
        else:
            return self_test()
    except CheckFailed as e:
        print("error: %s" % e, file=sys.stderr)
        return 1
    except Unsupported as e:
        print("error: %s" % e, file=sys.stderr)
        return 2
    except OSError as e:
        print("error: %s" % e, file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
