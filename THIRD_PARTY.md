# Third-party code and assets

Everything Bounce builds on that is not its own, pinned, with its licence (AGENTS.md § 3:
offline forever; third-party code pinned and listed here). Bounce itself is GPLv3.

| What | Version (pin) | Where | Licence | Used for |
|---|---|---|---|---|
| JUCE | 8.0.4 (git tag, `BOUNCE_JUCE_TAG`) | fetched at configure time (`src/plugin/CMakeLists.txt`) | GPLv3 (JUCE's GPL option; no splash, no closed modules) | the plugin: VST3, AU, Standalone, the editor |
| doctest | v2.4.11 (git tag) | fetched at configure time (`CMakeLists.txt`) | MIT | unit and regression tests (not shipped) |
| IM Fell English, Roman and Italic (Igino Marini) | `google/fonts` at commit `8d618a0e96499047423510abb2c5ee9f475b987a` (`ofl/imfellenglish`: `IMFeENrm28P.ttf`, `IMFeENit28P.ttf`; upstream `librefonts/imfellenglish` @ `4cc2472`) | vendored in `assets/fonts/` with `OFL.txt` and `METADATA.pb`; built into the binary (`BounceFonts`, JUCE BinaryData) | SIL Open Font License 1.1, Reserved Font Name "IM FELL English" (shipped unmodified, under its own name) | the header's name in the editor ("Bounce", beta, "Cuicui Instruments"; B5.7, D35 as amended: the controls use the system's sans serif); the same face as cuicui-instruments.com |

Font files, SHA-256 (as downloaded):

```
fe9705bbde51af802719246d4608d08d37bde956ab99d9a590da996a5221a24c  IMFeENrm28P.ttf
47cd75dce54b1f2e0831359d22d5e688f519d68ae45706b664fd310fd0e3ccf7  IMFeENit28P.ttf
2a3ca501fc4d5efcad9798531e3e06962b1e20c60e464f6cbd6c17630112c773  OFL.txt
```

The Cuicui Instruments drawings and `sand.js` (`~/Dev/web/cuicui-instruments2`) are the
author's own work, reused with permission (AGENTS.md § 3); they are not third-party.
