// presets.js — Categorized extended synth & FX preset browser tab.
(function () {
  'use strict';
  var $ = function (id) { return document.getElementById(id); };
  var presets = [];
  var activeCategory = 'All';
  var query = '';
  var loadedFile = '';

  function esc(s) {
    return String(s || '').replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
  }

  function categories() {
    var seen = { All: true };
    var list = ['All'];
    presets.forEach(function (p) {
      if (p.category && !seen[p.category]) {
        seen[p.category] = true;
        list.push(p.category);
      }
    });
    return list;
  }

  function render() {
    var catsEl = $('presetcats');
    var gridEl = $('presetgrid');
    var countEl = $('presetcount');
    if (!catsEl || !gridEl) return;

    catsEl.innerHTML = '';
    categories().forEach(function (cat) {
      var b = document.createElement('button');
      b.className = 'pcat' + (cat === activeCategory ? ' on' : '');
      b.textContent = cat;
      b.addEventListener('click', function () {
        activeCategory = cat;
        render();
      });
      catsEl.appendChild(b);
    });

    var q = query.trim().toLowerCase();
    var filtered = presets.filter(function (p) {
      if (activeCategory !== 'All' && p.category !== activeCategory) return false;
      if (!q) return true;
      var hay = (p.name + ' ' + p.category + ' ' + p.description + ' ' + (p.inspiredBy || '')).toLowerCase();
      return hay.indexOf(q) >= 0;
    });

    if (countEl) {
      countEl.textContent = filtered.length + ' of ' + presets.length + ' presets';
    }

    gridEl.innerHTML = '';
    if (!filtered.length) {
      gridEl.innerHTML = '<div class="pempty">No presets match this filter.</div>';
      return;
    }

    filtered.forEach(function (p) {
      var card = document.createElement('div');
      card.className = 'pcard' + (p.file === loadedFile ? ' loaded' : '');
      card.innerHTML =
        '<div class="pcard-top">' +
          '<span class="pcard-name">' + esc(p.name) + '</span>' +
          '<span class="pcard-badge">' + esc(p.type || 'synth') + '</span>' +
        '</div>' +
        '<div class="pcard-desc">' + esc(p.description) + '</div>' +
        '<div class="pcard-foot">' +
          '<span class="pcard-src">' + esc(p.inspiredBy || p.category) + '</span>' +
          '<button class="btn primary pload" type="button">' + (p.file === loadedFile ? 'Reload' : 'Load') + '</button>' +
        '</div>';

      card.querySelector('.pload').addEventListener('click', function () {
        loadedFile = p.file;
        post({ type: 'loadPreset', file: p.file });
        showTab('patch');
        render();
      });
      gridEl.appendChild(card);
    });
  }

  var searchEl = $('presetsearch');
  if (searchEl) {
    searchEl.addEventListener('input', function () {
      query = searchEl.value;
      render();
    });
    searchEl.addEventListener('keydown', function (e) {
      if (e.key !== 'Escape') e.stopPropagation();
    });
  }

  window.__setPresets = function (json) {
    try {
      var arr = JSON.parse(json || '[]');
      if (Array.isArray(arr)) presets = arr;
    } catch (_) {}
    render();
  };

  // Fallback fetch when opened directly in a browser with dev-mock.js
  if (!presets.length && typeof fetch === 'function') {
    fetch('presets/catalog.json').then(function (r) { return r.ok ? r.json() : []; }).then(function (arr) {
      if (Array.isArray(arr) && arr.length && !presets.length) {
        presets = arr;
        render();
      }
    }).catch(function () {});
  }
})();
