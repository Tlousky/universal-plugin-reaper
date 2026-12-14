# Third-party licenses

## CodeMirror 5.65.21

Vendored as `resources/codemirror.js`, `javascript.js`, `codemirror.css`, `sublime.js` (keymap), `closebrackets.js`, `matchbrackets.js`, `active-line.js`,
and the addons `search.js`, `searchcursor.js`, `dialog.js`,
`dialog.css`, `comment.js`. https://codemirror.net/5/

```
MIT License

Copyright (C) 2017 by Marijn Haverbeke <marijn@haverbeke.berlin> and others

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

## QuickJS-ng (v0.18.0)

Fetched at build time via CMake FetchContent. https://github.com/quickjs-ng/quickjs
MIT License.

## CLAP (1.2.11)

Fetched at build time via CMake FetchContent. https://github.com/free-audio/clap
MIT License.

## clap-wrapper (v0.18.0)

Fetched at build time via CMake FetchContent to wrap the CLAP target as `UniversalPlugin.vst3`. https://github.com/free-audio/clap-wrapper
MIT License.

## CHOC

Fetched at build time via CMake FetchContent. https://github.com/Tracktion/choc
ISC License.

## Instruments (wustep/instruments)

Physical-modeling acoustic presets in `resources/presets/wustep-*.js` (Concert Grand Piano, Concert Pedal Harp, Orchestral Glockenspiel, Orchestral Timpani, Bowed Violin & Cello, Concert Flute, Bb Clarinet, and Orchestral Brass) are adapted into real-time QuickJS `processBlock` patches from `wustep/instruments` (`packages/engine/src/core/`). https://github.com/wustep/instruments

```
MIT License

Copyright (c) 2026 Stephen Wu

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Additional open-source DSP preset inspirations

- **Open303** (Robin Schmidt, MIT) — inspired `resources/presets/acid-303.js`
- **Mutable Instruments Plaits** (Émilie Gillet, MIT) — inspired `resources/presets/plaits-macro-va.js` and `resources/presets/tr808-kit.js`
- **STK (Synthesis ToolKit)** (Perry R. Cook & Gary P. Scavone, MIT) — inspired `resources/presets/karplus-plucked-string.js`
- **Dexed / Chowning FM** — inspired `resources/presets/dx-electric-piano.js` and `resources/presets/fm-glass-bell.js`


