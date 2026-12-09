# Installers: licence agreement and privacy policy

**Rule: every LufsMaxx installer, on every platform, contains the licence agreement
(`legal/EULA.md`) and the privacy policy (`legal/PRIVACY.md`), word for word.** The user must
agree to the licence agreement before anything is installed.

| Platform | Installer | Licence agreement | Privacy policy | State |
|---|---|---|---|---|
| macOS | `LufsMaxx-<version>-macOS.pkg` | licence page (Agree / Disagree) | Read Me page | done |
| macOS | `LufsMaxx-VST3-macOS.zip` (manual install) | `EULA.html` in the zip | `PRIVACY.html` in the zip | done |
| Windows | `LufsMaxx-<version>-Windows-Setup.exe` | licence page | shown before install, or installed beside the plug-in | not built yet: see below |

## The texts

- `legal/EULA.md` and `legal/PRIVACY.md` are the owner's words, cut byte for byte from the
  owner's instructions with `sed -n`. Never edit them by hand, never retype them, never fix a word.
- `tools/legal_texts.py` holds their SHA-256 hashes. `render`, `check` and `self-test` stop with
  "owner text changed; update the hash only with the owner's new text" when a single byte
  differs. To change a text, take the owner's new text, cut it out with `sed -n` again, and only
  then update `OWNER_SHA256` in the script.
- `legal/.gitattributes` (`* -text`) keeps git from changing line endings in `legal/` (for
  example on a Windows checkout with `core.autocrlf`).
- The installer pages are HTML made from the markdown by `tools/legal_texts.py render` (Python 3
  standard library only). It accepts only a strict markdown subset (headings, paragraphs,
  `- ` lists, `**bold**`), and anything else stops it. `check` reads the HTML back and proves
  that every heading, paragraph and list item has exactly the markdown's words, in order, with
  the same bold parts, and that the page has no script, link or outside resource.

## macOS (done)

`.github/workflows/build.yml`, macOS job:

1. **Render licence texts**: `render` writes `EULA.html` and `PRIVACY.html` to
   `$RUNNER_TEMP/legal`, then `check` proves them.
2. **Add licence texts to the bundle**: the two pages and `legal/THIRD-PARTY-NOTICES.txt` go into
   `LufsMaxx.vst3/Contents/Resources`, before signing, so the signature covers them.
3. **Package zip**: the same three files go beside `LufsMaxx.vst3`. `packaging/INSTALL-macOS.txt`
   names them.
4. **Build installer**:
   - `productbuild --synthesize` writes the distribution file for the one component
     (`LufsMaxx-component.pkg`, identifier `com.anymeans.lufsmaxx.pkg`).
   - `legal_texts.py distribution` adds `<license file="EULA.html" mime-type="text/html"/>` and
     `<readme file="PRIVACY.html" mime-type="text/html"/>`. The rest of the file stays as
     productbuild wrote it.
   - `productbuild --distribution ... --resources "$RUNNER_TEMP/legal" --package-path "$RUNNER_TEMP"`
     builds the installer. The signed path (Developer ID) and the unsigned path use the same
     command, so both get the pages.
   - `pkgutil --expand` and `legal_texts.py check-pkg` then prove it: the distribution has exactly
     one licence page and one Read Me page, `Resources` holds the same bytes as the rendered
     pages, and the one component is `LufsMaxx-component.pkg`.

What the user sees when opening the `.pkg`: Introduction, **Read Me** (the privacy policy),
**License** (the licence agreement; Continue asks Agree or Disagree), then the usual install
steps. Installing from the command line (`sudo installer -pkg`, as the CI test does) does not ask.

**The name on the signature.** The signed installer and plug-in still show the old company name,
not AnyMeans Audio: it is the name on the two Developer ID certificates. Users see it when they
click the lock in Installer, and in the signature details (`pkgutil --check-signature`,
`codesign -dv`). The build must use the certificate names exactly (`APP_IDENTITY` and
`INSTALLER_IDENTITY` in `.github/workflows/build.yml`), or signing fails, so this cannot be
fixed in the repository. Only new Developer ID certificates issued to AnyMeans Audio remove it.
Then, together: replace the secrets `MACOS_APP_CERT_P12_BASE64`,
`MACOS_INSTALLER_CERT_P12_BASE64` and `MACOS_CERT_P12_PASSWORD`; change `APP_IDENTITY` and
`INSTALLER_IDENTITY`; and if the team ID changes, change `TEAM_ID` in `tools/check_repo_names.sh`
(the guard that both CI jobs run, in the step **Check store address and business name**)
and the team ID in the comment above **Import signing certificates**.

Check the texts locally (Linux or macOS, no network, no macOS tools needed):

```sh
python3 -I tools/legal_texts.py self-test
python3 -I tools/legal_texts.py render legal/EULA.md legal/PRIVACY.md --out build/legal
python3 -I tools/legal_texts.py check legal/EULA.md legal/PRIVACY.md --html build/legal
```

`self-test` runs the tests in `tools/legal_texts_test.py` (kept apart, so that
`tools/legal_texts.py`, which renders and checks the texts, stays short and easy to read). They
also run `distribution` and `check-pkg` on samples shaped like real productbuild output, with and
without `standalone="no"` in the XML declaration. The Linux CI job runs these three commands on
every push (step **Check licence texts**); the real installer is only built on the macOS runner.

The old store address and the old company name are kept out by `tools/check_repo_names.sh`
(both CI jobs run it; run it locally with `bash tools/check_repo_names.sh`).

## Windows (future installer)

There is no Windows installer yet. When one is added (Inno Setup,
`LufsMaxx-<version>-Windows-Setup.exe`), it must:

- show `legal/EULA.md` as its licence page (`LicenseFile=`), so nothing installs until the user
  accepts it;
- show `legal/PRIVACY.md` before installing (`InfoBeforeFile=`), or install it beside the
  plug-in (showing it is better);
- install `legal/THIRD-PARTY-NOTICES.txt` beside the plug-in (in the VST3 bundle's
  `Contents/Resources`, as on macOS).

Inno Setup shows plain text or RTF, not HTML. So first add a TXT or RTF renderer to
`tools/legal_texts.py`, with its own check that the rendered words equal the markdown words (as
`check` does for HTML), and run both in the Windows job before the installer is built. Never
retype the texts. Then fill in the Windows row of the table above.

## Audio Unit (later)

The AU format compiles in Apple's AudioUnitSDK (Apache-2.0). When AU ships, add its licence text
from JUCE's `modules/juce_audio_plugin_client/AU/AudioUnitSDK/LICENSE.txt` to
`legal/THIRD-PARTY-NOTICES.txt` (copied, never retyped), and put the same pages and notices into
the AU component's `Contents/Resources`.

## Third-party notices

`legal/THIRD-PARTY-NOTICES.txt` lists JUCE, Monocypher, the two fonts, and the libraries inside
JUCE that LufsMaxx builds (from JUCE's `JUCE.spdx.json`). Each licence text is copied
unchanged from the component's own file (the font licences keep their Windows line ends). When
JUCE is upgraded (`GIT_TAG` in `CMakeLists.txt`), `legal_texts.py self-test` fails until every
"JUCE <version>" in the notices and in `README.md` names the new version. Before changing them,
check `JUCE.spdx.json` of the new version for new or changed packages.

## What an installer never touches

An installer only puts the plug-in in place. It never writes or removes the user settings file
(`<app data>/Anymeans/LufsMaxx/Settings.xml`: the **Check for updates** choice and the update
check's state), the activation file (`<app data>/Anymeans/LufsMaxx.activation`) or the presets
(`<app data>/Anymeans/LufsMaxx/Presets`). A Windows installer must keep to the same rule.
