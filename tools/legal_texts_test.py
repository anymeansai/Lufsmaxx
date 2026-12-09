#!/usr/bin/env python3
"""Tests for tools/legal_texts.py, kept apart so that the script that renders and checks the texts
stays short. Python 3 standard library only, no network. Run them with either of:

  python3 -I tools/legal_texts.py self-test     (as CI does)
  python3 -I tools/legal_texts_test.py

What they cover:
  1-3  render and check: a sample with every supported construct, every unsupported construct,
       and every kind of change to a page
  4    the owner's texts in legal/: the hashes match, and a changed copy is caught
  5-6  distribution and check-pkg on samples shaped like productbuild output
  7    LICENSE is proprietary and the files it names exist
  8    the third-party notices and README.md name the JUCE version CMakeLists.txt fetches
  9    neither script has raw invisible characters
"""

import contextlib
import importlib.util
import io
import re
import sys
import tempfile
import unicodedata
import xml.etree.ElementTree as ET
from pathlib import Path

lt = None   # the legal_texts module under test (set by run)


def load_legal_texts():
    """Load tools/legal_texts.py from beside this file (python3 -I does not search this folder)."""
    path = Path(__file__).resolve().with_name("legal_texts.py")
    spec = importlib.util.spec_from_file_location("legal_texts", path)
    module = importlib.util.module_from_spec(spec)
    sys.modules["legal_texts"] = module
    spec.loader.exec_module(module)
    return module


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
    "zero-width space": "zero\u200bwidth\n",
    "line separator": "one\u2028two\n",
    "heading closing hashes": "## Heading ##\n",
}


def juce_version(cmake_text):
    """The JUCE version a CMakeLists.txt fetches: the GIT_TAG of FetchContent_Declare(JUCE ...)."""
    found = re.findall(r"FetchContent_Declare\(\s*JUCE\b[^)]*?\bGIT_TAG\s+([^\s)]+)", cmake_text)
    if len(found) != 1:
        raise lt.CheckFailed("CMakeLists.txt: expected one FetchContent_Declare(JUCE ... GIT_TAG ...), found %d"
                          % len(found))
    tag = found[0]
    return tag[1:] if re.match(r"v[0-9]", tag) else tag


def juce_mentions(text):
    """Every "JUCE <version>" in a text, for example "JUCE 9.0.6"."""
    return re.findall(r"\bJUCE v?([0-9]+(?:\.[0-9]+)+)", text)


def _run(argv):
    """Run lt.main() quietly; return (exit code, stderr text)."""
    err = io.StringIO()
    with contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
        code = lt.main(argv)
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


def with_standalone_no(xml):
    """The same sample with standalone="no" in the XML declaration, as productbuild usually writes it."""
    changed = xml.replace('<?xml version="1.0" encoding="utf-8"?>',
                          '<?xml version="1.0" encoding="utf-8" standalone="no"?>', 1)
    assert changed != xml, "the sample has no plain XML declaration"
    return changed


def run(module):
    """Run every test on the legal_texts module; return the exit code (0 all passed, 1 a test failed)."""
    global lt
    lt = module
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
        page = lt.render_html(SAMPLE_MD)
        expect("render: sample gives the expected body", page.endswith(SAMPLE_BODY), page)
        expect("render: deterministic", lt.render_html(SAMPLE_MD) == page)
        expect("render: no script, link or external resource",
               not re.search(r"<script|<link|<a |<img|src=|href=|url\(|@import", page))
        expect("render: title is the h1 text",
               "<title>Sample — Crème &amp; &quot;Co&quot;</title>" in page)
        try:
            blocks = lt.check_page(SAMPLE_MD, page, "sample")
            expect("check: sample passes", blocks == 8, "blocks %d" % blocks)
        except Exception as e:
            expect("check: sample passes", False, str(e))

        # 2. Every construct outside the subset stops with exit 2.
        for name, body in FORBIDDEN_SAMPLES.items():
            doc = "# Title\n\n" + body
            expect("render refuses: %s" % name, raises(lambda d=doc: lt.render_html(d), lt.Unsupported))
        expect("render refuses: missing final newline", raises(lambda: lt.render_html("# Title\n\nText"), lt.Unsupported))
        expect("render refuses: no title line", raises(lambda: lt.render_html("Text\n"), lt.Unsupported))
        expect("render refuses: empty file", raises(lambda: lt.render_html(""), lt.Unsupported))
        expect("render refuses: byte order mark", raises(lambda: lt.render_html("\ufeff# T\n"), lt.Unsupported))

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
            expect("check catches %s" % name, raises(lambda c=changed: lt.check_page(SAMPLE_MD, c, "x"), lt.CheckFailed))

        # 4. The owner's texts: the hashes match, and any change is caught (exit 1).
        legal = lt.REPO / "legal"
        out = tmp / "html"
        for name in sorted(lt.OWNER_SHA256):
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
            new = lt.add_pages(SYNTH_XML.encode("utf-8"))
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
        dist.write_text(with_standalone_no(SYNTH_XML), encoding="utf-8")
        code, err = _run(["distribution", str(dist)])
        expect('distribution: standalone="no" sample gets the pages right after the root start tag',
               code == 0 and dist.read_text(encoding="utf-8") == with_standalone_no(SYNTH_WITH_PAGES), err)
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
        def fake_pkg(name, xml=EXPANDED_XML, pages=(lt.LICENSE_PAGE, lt.README_PAGE), component=True, page_bytes=None):
            root = tmp / ("pkg-" + name)
            (root / "Resources").mkdir(parents=True)
            (root / "Distribution").write_text(xml, encoding="utf-8")
            for p in pages:
                rendered = out / p
                (root / "Resources" / p).write_bytes(
                    page_bytes or (rendered.read_bytes() if rendered.is_file() else b"not rendered"))
            if component:
                (root / lt.COMPONENT_NAME).mkdir()
            return root

        cases = {
            "a good installer": (fake_pkg("good"), 0),
            'a good installer with standalone="no"': (fake_pkg("standalone", xml=with_standalone_no(EXPANDED_XML)), 0),
            "EULA.html missing": (fake_pkg("noeula", pages=(lt.README_PAGE,)), 1),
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
    lic_path = lt.REPO / "LICENSE"
    lic = lic_path.read_text(encoding="utf-8") if lic_path.is_file() else ""
    expect("LICENSE exists", lic_path.is_file())
    for ref in ("legal/EULA.md", "legal/THIRD-PARTY-NOTICES.txt"):
        expect("LICENSE names %s" % ref, ref in lic.replace("\n", " "))
        expect("%s exists" % ref, (lt.REPO / ref).is_file())
    expect("LICENSE says AnyMeans Audio, all rights reserved",
           "AnyMeans Audio. All rights reserved." in lic)
    for phrase in ("GNU", "General Public License", "MIT License", "Apache License",
                   "Permission is hereby granted", "Redistribution and use"):
        expect("LICENSE has no open-source licence text (%s)" % phrase, phrase not in lic)
    notices_path = lt.REPO / "legal" / "THIRD-PARTY-NOTICES.txt"
    notices = notices_path.read_bytes().decode("utf-8", "replace") if notices_path.is_file() else ""

    # 8. The notices (and the README) name the JUCE version that CMakeLists.txt fetches, so a JUCE
    #    upgrade fails here until the notices are checked again (docs/INSTALLERS.md).
    sample_cmake = ("FetchContent_Declare(JUCE\n    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git\n"
                    "    GIT_TAG        9.0.6\n    GIT_SHALLOW    TRUE)\n")
    expect("juce_version: reads GIT_TAG", juce_version(sample_cmake) == "9.0.6")
    expect("juce_version: drops a leading v", juce_version(sample_cmake.replace("9.0.6", "v9.1.0")) == "9.1.0")
    expect("juce_version: refuses a file without JUCE", raises(lambda: juce_version("project(X)\n"), lt.CheckFailed))
    expect("juce_version: refuses two JUCE blocks", raises(lambda: juce_version(sample_cmake * 2), lt.CheckFailed))
    expect("juce_mentions: finds every version", juce_mentions("JUCE 9.0.6, a; JUCE 9.1 (b) JUCE v10.0.1") == ["9.0.6", "9.1", "10.0.1"])
    try:
        juce = juce_version((lt.REPO / "CMakeLists.txt").read_text(encoding="utf-8"))
        expect("CMakeLists.txt fetches one JUCE version (%s)" % juce, True)
    except (OSError, lt.CheckFailed) as e:
        juce = "(unknown)"
        expect("CMakeLists.txt fetches one JUCE version", False, str(e))
    for entry in ("=== JUCE ===\nJUCE %s, Copyright (c) Raw Material Software Limited, https://juce.com\n" % juce,
                  "=== Monocypher ===", "=== Space Grotesk (font) ===", "=== DM Mono (font) ===",
                  "VST is a trademark of Steinberg Media Technologies GmbH."):
        expect("THIRD-PARTY-NOTICES.txt has %r" % entry.split("\n")[0], entry in notices)
    for name, text in (("THIRD-PARTY-NOTICES.txt", notices),
                       ("README.md", (lt.REPO / "README.md").read_text(encoding="utf-8"))):
        other = sorted(set(v for v in juce_mentions(text) if v != juce))
        expect("%s names only JUCE %s (the version CMakeLists.txt fetches)" % (name, juce), not other,
               "also names JUCE " + ", ".join(other))

    # 9. Neither script has raw invisible characters (they belong in escapes, see legal_texts.py).
    for own_path in (Path(lt.__file__), Path(__file__)):
        own = own_path.read_text(encoding="utf-8")
        raw = sorted(set("U+%04X" % ord(c) for c in own if unicodedata.category(c) in lt.INVISIBLE_CATEGORIES))
        expect("%s has no raw invisible characters" % own_path.name, not raw, " ".join(raw))

    failed = [r for r in results if not r[1]]
    for name, ok, detail in results:
        if not ok:
            print("FAIL %s" % name)
            if detail:
                print("     " + detail.strip().replace("\n", "\n     ")[:2000])
    print("self-test: %d of %d checks passed" % (len(results) - len(failed), len(results)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.dont_write_bytecode = True
    sys.exit(run(load_legal_texts()))
