'use strict';
// Structural regression tests for the editor HTML/JS UI:
// 1. Every inline <script> in resources/index.html and every external UI script parses cleanly.
// 2. Every static DOM id referenced via getElementById('...') or $('...') across
//    index.html, chat.js, presets.js, and knobs.js actually exists in index.html
//    (catches missing-element crashes like the removed #chateffort that aborted
//    index.html before window.__setCode was defined).
// 3. Every preset in resources/presets/catalog.json exists on disk and has required fields.
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const { ROOT } = require('./host');

const RES = path.join(ROOT, 'resources');
const html = fs.readFileSync(path.join(RES, 'index.html'), 'utf8');

function extractHtmlIds(doc) {
  const ids = new Set();
  const re = /\bid="([^"]+)"/g;
  let m;
  while ((m = re.exec(doc))) ids.add(m[1]);
  return ids;
}

function extractInlineScripts(doc) {
  const scripts = [];
  const re = /<script(?:\s[^>]*)?>([\s\S]*?)<\/script>/gi;
  let m;
  while ((m = re.exec(doc))) {
    if (m[1].trim()) scripts.push(m[1]);
  }
  return scripts;
}

test('all inline scripts in index.html and external UI scripts have valid JS syntax', () => {
  const inline = extractInlineScripts(html);
  assert.ok(inline.length >= 3, 'expected inline scripts in index.html');
  inline.forEach((code, i) => {
    assert.doesNotThrow(() => new vm.Script(code, { filename: `index.html#script-${i}` }));
  });
  for (const file of ['chat.js', 'presets.js', 'knobs.js', 'ui-host.js']) {
    const src = fs.readFileSync(path.join(RES, file), 'utf8');
    assert.doesNotThrow(() => new vm.Script(src, { filename: file }));
  }
});

test('all static DOM IDs referenced by index.html, chat.js, presets.js, and knobs.js exist in index.html', () => {
  const htmlIds = extractHtmlIds(html);
  const files = [
    { name: 'index.html', src: extractInlineScripts(html).join('\n') },
    { name: 'chat.js', src: fs.readFileSync(path.join(RES, 'chat.js'), 'utf8') },
    { name: 'presets.js', src: fs.readFileSync(path.join(RES, 'presets.js'), 'utf8') },
    { name: 'knobs.js', src: fs.readFileSync(path.join(RES, 'knobs.js'), 'utf8') },
  ];
  const missing = [];
  for (const f of files) {
    const re = /(?:document\.getElementById|\$)\(\s*['"]([A-Za-z0-9_-]+)['"]\s*\)/g;
    let m;
    while ((m = re.exec(f.src))) {
      if (!htmlIds.has(m[1])) missing.push(`${f.name}: #${m[1]}`);
    }
    const arrRe = /\[([^\]]+)\]\.forEach\s*\(\s*function\s*\(\s*id\s*\)\s*\{\s*var\s+\w+\s*=\s*document\.getElementById\(id\)/g;
    while ((m = arrRe.exec(f.src))) {
      const itemRe = /['"]([A-Za-z0-9_-]+)['"]/g;
      let im;
      while ((im = itemRe.exec(m[1]))) {
        if (!htmlIds.has(im[1])) missing.push(`${f.name}: #${im[1]} (forEach)`);
      }
    }
  }
  assert.deepEqual(missing, [], `Missing DOM elements referenced in UI scripts: ${missing.join(', ')}`);
});

test('index.html defines all native-to-page bridge callbacks expected by UPEditor.cpp', () => {
  const required = [
    '__setCode',
    '__setLibraryCode',
    '__setStatus',
    '__setLoad',
    '__setEngineAlive',
    '__appendLog',
    '__setPatchFiles',
    '__setLibraryFiles',
    '__setThemePref',
    '__setListedParameters',
  ];
  for (const fn of required) {
    assert.ok(html.includes(`window.${fn}`), `index.html must define window.${fn}`);
  }
  const chatSrc = fs.readFileSync(path.join(RES, 'chat.js'), 'utf8');
  assert.ok(chatSrc.includes('window.__setAISettings'), 'chat.js must define window.__setAISettings');
  const presetsSrc = fs.readFileSync(path.join(RES, 'presets.js'), 'utf8');
  assert.ok(presetsSrc.includes('window.__setPresets'), 'presets.js must define window.__setPresets');
});

test('presets catalog.json entries are well-formed and every preset file exists', () => {
  const catalogPath = path.join(RES, 'presets', 'catalog.json');
  const catalog = JSON.parse(fs.readFileSync(catalogPath, 'utf8'));
  assert.ok(Array.isArray(catalog) && catalog.length >= 15);
  for (const p of catalog) {
    assert.ok(p.file && p.name && p.category && p.type && p.description, `invalid preset entry: ${JSON.stringify(p)}`);
    const full = path.join(RES, 'presets', p.file);
    assert.ok(fs.existsSync(full), `missing preset file: ${p.file}`);
  }
});
