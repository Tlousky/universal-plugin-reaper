// chat.js — Multi-provider Help tab (Anthropic, OpenAI, Google Gemini).
// Persists provider/model/API keys via native saveAISettings (~/Music/Universal Plug-In/ai-settings.json)
// and calls the selected provider's HTTPS API directly with AbortController support.
(function () {
  'use strict';
  var $ = function (id) { return document.getElementById(id); };
  var transcriptEl = $('transcript');
  var inputEl = $('chatinput');
  var providerEl = $('chatprovider');
  var modelEl = $('chatmodel');
  var chatEl = $('chat');

  var PROVIDERS = {
    anthropic: {
      name: 'Anthropic',
      placeholder: 'sk-ant-…',
      keyUrl: 'https://console.anthropic.com/settings/keys',
      keyHost: 'console.anthropic.com',
      models: [
        ['claude-sonnet-4-6', 'Claude Sonnet 4.6', 'fast and strong for most patches'],
        ['claude-opus-4-6', 'Claude Opus 4.6', 'most capable for complex DSP'],
        ['claude-haiku-4-5', 'Claude Haiku 4.5', 'quickest and lowest cost']
      ]
    },
    openai: {
      name: 'OpenAI',
      placeholder: 'sk-…',
      keyUrl: 'https://platform.openai.com/api-keys',
      keyHost: 'platform.openai.com',
      models: [
        ['gpt-4.1', 'GPT-4.1', 'strong coding and DSP generation'],
        ['gpt-4.1-mini', 'GPT-4.1 Mini', 'fast and economical'],
        ['o4-mini', 'o4-mini', 'reasoning model for tricky DSP bugs'],
        ['gpt-4o', 'GPT-4o', 'general-purpose multimodal model']
      ]
    },
    gemini: {
      name: 'Gemini',
      placeholder: 'AIza…',
      keyUrl: 'https://aistudio.google.com/apikey',
      keyHost: 'aistudio.google.com',
      models: [
        ['gemini-2.5-flash', 'Gemini 2.5 Flash', 'fast, high quality, low cost'],
        ['gemini-2.5-pro', 'Gemini 2.5 Pro', 'deepest reasoning for complex synths'],
        ['gemini-2.0-flash', 'Gemini 2.0 Flash', 'lightweight and quick']
      ]
    }
  };

  var settings = {
    provider: 'anthropic',
    models: {
      anthropic: 'claude-sonnet-4-6',
      openai: 'gpt-4.1',
      gemini: 'gemini-2.5-flash'
    },
    keys: {
      anthropic: '',
      openai: '',
      gemini: ''
    }
  };

  var history = [];
  var busy = false;
  var activeAbort = null;
  var replacingKey = false;

  function currentProvider() { return PROVIDERS[settings.provider] || PROVIDERS.anthropic; }
  function currentModel() {
    var p = settings.provider;
    return (settings.models && settings.models[p]) || currentProvider().models[0][0];
  }
  function currentKey() {
    return (settings.keys && settings.keys[settings.provider]) || '';
  }

  function saveSettings() {
    var json = JSON.stringify(settings);
    try { localStorage.setItem('up.aiSettings', json); } catch (_) {}
    post({ type: 'saveAISettings', json: json });
  }

  window.__setAISettings = function (json) {
    try {
      var parsed = JSON.parse(json || '{}');
      if (parsed && typeof parsed === 'object') {
        if (parsed.provider && PROVIDERS[parsed.provider]) settings.provider = parsed.provider;
        if (parsed.models && typeof parsed.models === 'object') {
          Object.keys(PROVIDERS).forEach(function (k) {
            if (parsed.models[k]) settings.models[k] = parsed.models[k];
          });
        }
        if (parsed.keys && typeof parsed.keys === 'object') {
          Object.keys(PROVIDERS).forEach(function (k) {
            if (typeof parsed.keys[k] === 'string') settings.keys[k] = parsed.keys[k];
          });
        }
      }
    } catch (_) {}
    applySettingsToUI();
  };

  // Load browser fallback cache if running outside native host
  try {
    var cached = localStorage.getItem('up.aiSettings');
    if (cached) window.__setAISettings(cached);
  } catch (_) {}

  // ---- keyboard toggle (Ctrl/Cmd+J) ----
  function onChatTab() { return tab === 'chat'; }
  function toggleChat() {
    if (onChatTab()) { showTab(lastCodeTab); activeCm.focus(); }
    else { showTab('chat'); setTimeout(function () { inputEl.focus(); }, 0); }
  }
  document.addEventListener('keydown', function (e) {
    if ((e.metaKey || e.ctrlKey) && !e.altKey && (e.key === 'j' || e.key === 'J' || e.code === 'KeyJ')) {
      e.preventDefault(); e.stopPropagation();
      if (e.shiftKey) post({ type: 'popOut' });
      else toggleChat();
    }
  }, true);

  if ($('popbtn')) {
    $('popbtn').addEventListener('click', function () { post({ type: 'popOut' }); });
  }
  window.__setPoppedOut = function () {};

  // ---- provider & model UI ----
  function populateModels() {
    var p = currentProvider();
    var selModel = currentModel();
    modelEl.innerHTML = '';
    p.models.forEach(function (m) {
      var o = document.createElement('option');
      o.value = m[0];
      o.textContent = m[1];
      modelEl.appendChild(o);
    });
    modelEl.value = selModel;

    var modelsBox = $('models');
    if (modelsBox) {
      modelsBox.innerHTML = '';
      p.models.forEach(function (m) {
        var b = document.createElement('button');
        b.className = 'model' + (m[0] === selModel ? ' on' : '');
        b.setAttribute('data-model', m[0]);
        b.innerHTML = '<span class="r"></span><span><b>' + esc(m[1]) + '</b><span class="w">' + esc(m[2]) + '</span></span>';
        b.addEventListener('click', function () {
          settings.models[settings.provider] = m[0];
          applySettingsToUI();
          saveSettings();
        });
        modelsBox.appendChild(b);
      });
    }
  }

  function applySettingsToUI() {
    var p = currentProvider();
    var hasKey = !!currentKey();
    if (providerEl) providerEl.value = settings.provider;
    populateModels();
    if (window.__fitSelect) {
      if (providerEl) window.__fitSelect(providerEl);
      window.__fitSelect(modelEl);
    }
    var seg = $('providerseg');
    if (seg) {
      Array.prototype.forEach.call(seg.querySelectorAll('button'), function (b) {
        b.classList.toggle('on', b.getAttribute('data-provider') === settings.provider);
      });
    }
    if ($('chatkey')) $('chatkey').placeholder = p.placeholder;
    if ($('keysaved')) $('keysaved').style.display = hasKey ? '' : 'none';
    if ($('keyform')) $('keyform').style.display = hasKey && !replacingKey ? 'none' : '';
    if ($('keyhint')) {
      $('keyhint').style.display = hasKey ? 'none' : '';
      $('keyhint').innerHTML = 'No ' + esc(p.name) + ' key yet? Create one at <a href="#" data-url="' + esc(p.keyUrl) + '">' + esc(p.keyHost) + '</a>.';
      var link = $('keyhint').querySelector('a');
      if (link) link.addEventListener('click', function (e) { e.preventDefault(); post({ type: 'openURL', url: p.keyUrl }); });
    }
    if ($('chatproviderlabel')) $('chatproviderlabel').textContent = p.name;
    refreshIntro();
  }

  if (providerEl) {
    providerEl.addEventListener('change', function () {
      settings.provider = providerEl.value;
      replacingKey = false;
      applySettingsToUI();
      saveSettings();
    });
  }
  modelEl.addEventListener('change', function () {
    settings.models[settings.provider] = modelEl.value;
    applySettingsToUI();
    saveSettings();
  });

  var segEl = $('providerseg');
  if (segEl) {
    Array.prototype.forEach.call(segEl.querySelectorAll('button'), function (b) {
      b.addEventListener('click', function () {
        settings.provider = b.getAttribute('data-provider');
        replacingKey = false;
        applySettingsToUI();
        saveSettings();
      });
    });
  }

  function openSettings() {
    replacingKey = false;
    applySettingsToUI();
    window.__openSheet('claudesheet');
    if (!currentKey()) setTimeout(function () { $('chatkey').focus(); }, 0);
  }
  $('chatgear').addEventListener('click', openSettings);
  $('keyreplace').addEventListener('click', function () {
    replacingKey = true;
    applySettingsToUI();
    $('chatkey').focus();
  });
  $('chatkeysave').addEventListener('click', function () {
    var key = $('chatkey').value.trim();
    if (!key) return;
    settings.keys[settings.provider] = key;
    $('chatkey').value = '';
    replacingKey = false;
    applySettingsToUI();
    saveSettings();
    window.__closeSheet();
  });
  $('chatkey').addEventListener('keydown', function (e) {
    if (e.key === 'Enter') $('chatkeysave').click();
    if (e.key !== 'Escape') e.stopPropagation();
  });
  $('chatclear').addEventListener('click', function () {
    if (busy) return;
    history = [];
    transcriptEl.innerHTML = '';
    refreshIntro();
  });

  // ---- intro & composer ----
  function refreshIntro() {
    if (!chatEl) return;
    chatEl.classList.toggle('fresh', !transcriptEl.firstChild);
    chatEl.classList.toggle('nokey', !currentKey());
    $('chatclear').disabled = !transcriptEl.firstChild;
  }
  new MutationObserver(refreshIntro).observe(transcriptEl, { childList: true });

  Array.prototype.forEach.call(chatEl.querySelectorAll('#chatintro .tries .try'), function (b) {
    b.addEventListener('click', function () { inputEl.value = b.textContent; autoGrow(); inputEl.focus(); });
  });
  $('chataddkey').addEventListener('click', openSettings);
  Array.prototype.forEach.call(chatEl.querySelectorAll('#chatintro [data-help]'), function (b) {
    b.addEventListener('click', function () {
      var what = b.getAttribute('data-help');
      if (what === 'api') post({ type: 'openURL', url: 'https://github.com/Tlousky/universal-plugin-reaper/blob/main/docs/api.md' });
      else if (what === 'keys') window.__openSheet('aboutsheet');
      else if (what === 'examples') showTab('presets');
    });
  });

  function autoGrow() { inputEl.style.height = 'auto'; inputEl.style.height = Math.min(160, inputEl.scrollHeight) + 'px'; }
  inputEl.addEventListener('input', autoGrow);
  inputEl.addEventListener('keydown', function (e) {
    if ((e.metaKey || e.ctrlKey) && e.key === 'Enter') { e.preventDefault(); send(); }
    else if (e.key === 'Escape' && busy) { e.preventDefault(); stopTurn(); }
    if (!((e.metaKey || e.ctrlKey) && (e.key === 'j' || e.key === 'J'))) e.stopPropagation();
  });
  $('chatsend').addEventListener('click', send);
  $('chatstop').addEventListener('click', stopTurn);

  function setBusy(b) {
    busy = b;
    document.body.classList.toggle('chat-busy', b);
    $('tabchat').classList.toggle('busy', b);
    if (b) $('tabchat').classList.remove('error');
  }
  window.__chatSetBusy = setBusy;

  function stopTurn() {
    if (activeAbort) {
      activeAbort.abort();
      activeAbort = null;
    }
    setBusy(false);
  }

  // ---- rendering helpers ----
  function esc(s) { return String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;'); }
  function renderSimpleMarkdown(text) {
    var html = '';
    var parts = String(text || '').split(/```([a-zA-Z0-9_-]*)\n([\s\S]*?)```/g);
    for (var i = 0; i < parts.length; i += 3) {
      var prose = parts[i];
      if (prose) {
        html += prose.split(/\n{2,}/).map(function (p) {
          var s = esc(p).replace(/`([^`]+)`/g, '<code>$1</code>')
                        .replace(/\*\*([^*]+)\*\*/g, '<b>$1</b>')
                        .replace(/\n/g, '<br>');
          return '<p>' + s + '</p>';
        }).join('');
      }
      if (i + 2 < parts.length) {
        html += '<pre class="code"><code>' + esc(parts[i + 2]) + '</code></pre>';
      }
    }
    return html;
  }

  function extractFirstJsBlock(text) {
    var m = /```(?:js|javascript)?\n([\s\S]*?)```/.exec(String(text || ''));
    return m ? m[1].trim() : null;
  }

  function appendMsg(role, content, codeBlock) {
    var div = document.createElement('div');
    div.className = 'msg ' + role;
    if (role === 'user') {
      div.textContent = content;
    } else {
      div.innerHTML = renderSimpleMarkdown(content);
      if (codeBlock) {
        var bar = document.createElement('div');
        bar.style.cssText = 'display:flex;gap:8px;margin-top:8px;';
        var prevCode = cm.getValue();
        var applyBtn = document.createElement('button');
        applyBtn.className = 'btn primary';
        applyBtn.textContent = 'Apply & Save to Patch';
        var revertBtn = document.createElement('button');
        revertBtn.className = 'btn';
        revertBtn.textContent = 'Revert';
        revertBtn.style.display = 'none';

        applyBtn.addEventListener('click', function () {
          prevCode = cm.getValue();
          cm.setValue(codeBlock);
          post({ type: 'save', code: codeBlock, reset: false, reload: false });
          revertBtn.style.display = '';
          applyBtn.textContent = 'Applied';
        });
        revertBtn.addEventListener('click', function () {
          cm.setValue(prevCode);
          post({ type: 'save', code: prevCode, reset: false, reload: false });
          revertBtn.style.display = 'none';
          applyBtn.textContent = 'Apply & Save to Patch';
        });
        bar.appendChild(applyBtn);
        bar.appendChild(revertBtn);
        div.appendChild(bar);
      }
    }
    transcriptEl.appendChild(div);
    transcriptEl.scrollTop = transcriptEl.scrollHeight;
    return div;
  }

  function buildSystemPrompt() {
    var patchCode = cm ? cm.getValue() : '';
    var statusText = ($('status') && $('status').title) ? $('status').title : '';
    return [
      'You are an expert audio DSP assistant inside Universal Plug-In for REAPER.',
      'Patches are plain JavaScript evaluated inside a real-time audio engine with runtime.js and default-library/library.js loaded.',
      'Core API: param(name, { min, max, default, unit, curve, step, choices }) returns a signal with .value.',
      'Globals: sampleRate, maxFrames, numInputs, numOutputs, state (persists across saves), log(...), probe(name).',
      'Built-in library classes: Voice, Synth({ voice, maxVoices }), ADSR(a,d,s,r), Sine, Saw, Pulse, Triangle, Noise, SVF, Biquad, Delay, OnePole, DCBlocker, Smoother, clamp, mtof, db2lin.',
      'Hooks: function onMidi(m) { ... } and function process(inputs, outputs) { outputs[0] = ...; outputs[1] = ...; }.',
      'Always keep output bounded within [-1, 1] (e.g. synth.limit() or Math.tanh).',
      'When writing or modifying a patch, return a complete runnable ```js code block.',
      '',
      'Current patch code:',
      '```js',
      patchCode.slice(0, 12000),
      '```',
      statusText ? ('Last engine status: ' + statusText) : ''
    ].join('\n');
  }

  // ---- provider API callers ----
  async function callAnthropic(apiKey, model, systemPrompt, messages, signal) {
    var resp = await fetch('https://api.anthropic.com/v1/messages', {
      method: 'POST',
      signal: signal,
      headers: {
        'content-type': 'application/json',
        'x-api-key': apiKey,
        'anthropic-version': '2023-06-01',
        'anthropic-dangerous-direct-browser-access': 'true'
      },
      body: JSON.stringify({
        model: model,
        max_tokens: 4096,
        system: systemPrompt,
        messages: messages
      })
    });
    var data = await resp.json();
    if (!resp.ok) throw new Error((data.error && data.error.message) || ('Anthropic HTTP ' + resp.status));
    var text = (data.content || []).filter(function (c) { return c.type === 'text'; }).map(function (c) { return c.text; }).join('\n');
    return text || '(empty response)';
  }

  async function callOpenAI(apiKey, model, systemPrompt, messages, signal) {
    var oaMsgs = [{ role: 'system', content: systemPrompt }].concat(messages);
    var resp = await fetch('https://api.openai.com/v1/chat/completions', {
      method: 'POST',
      signal: signal,
      headers: {
        'content-type': 'application/json',
        'authorization': 'Bearer ' + apiKey
      },
      body: JSON.stringify({
        model: model,
        messages: oaMsgs
      })
    });
    var data = await resp.json();
    if (!resp.ok) throw new Error((data.error && data.error.message) || ('OpenAI HTTP ' + resp.status));
    return (data.choices && data.choices[0] && data.choices[0].message && data.choices[0].message.content) || '(empty response)';
  }

  async function callGemini(apiKey, model, systemPrompt, messages, signal) {
    var url = 'https://generativelanguage.googleapis.com/v1beta/models/' + encodeURIComponent(model) + ':generateContent?key=' + encodeURIComponent(apiKey);
    var contents = messages.map(function (m) {
      return {
        role: m.role === 'assistant' ? 'model' : 'user',
        parts: [{ text: m.content }]
      };
    });
    var resp = await fetch(url, {
      method: 'POST',
      signal: signal,
      headers: { 'content-type': 'application/json' },
      body: JSON.stringify({
        systemInstruction: { parts: [{ text: systemPrompt }] },
        contents: contents
      })
    });
    var data = await resp.json();
    if (!resp.ok) throw new Error((data.error && data.error.message) || ('Gemini HTTP ' + resp.status));
    var cand = data.candidates && data.candidates[0];
    var parts = (cand && cand.content && cand.content.parts) || [];
    return parts.map(function (p) { return p.text || ''; }).join('\n') || '(empty response)';
  }

  async function send() {
    var text = inputEl.value.trim();
    if (!text || busy) return;
    var key = currentKey();
    if (!key) { openSettings(); return; }

    inputEl.value = '';
    autoGrow();
    appendMsg('user', text);
    history.push({ role: 'user', content: text });
    setBusy(true);

    activeAbort = new AbortController();
    var pendingDiv = appendMsg('assistant', 'Thinking with ' + currentProvider().name + ' (' + currentModel() + ')…');

    try {
      var sys = buildSystemPrompt();
      var reply = '';
      if (settings.provider === 'anthropic') {
        reply = await callAnthropic(key, currentModel(), sys, history, activeAbort.signal);
      } else if (settings.provider === 'openai') {
        reply = await callOpenAI(key, currentModel(), sys, history, activeAbort.signal);
      } else {
        reply = await callGemini(key, currentModel(), sys, history, activeAbort.signal);
      }
      pendingDiv.remove();
      history.push({ role: 'assistant', content: reply });
      var codeBlock = extractFirstJsBlock(reply);
      appendMsg('assistant', reply, codeBlock);
    } catch (err) {
      pendingDiv.remove();
      history.pop();
      if (err && err.name === 'AbortError') {
        appendMsg('assistant', '*Stopped.*');
      } else {
        $('tabchat').classList.add('error');
        appendMsg('assistant', '**Error (' + currentProvider().name + '):** ' + (err && err.message ? err.message : String(err)));
      }
    } finally {
      activeAbort = null;
      setBusy(false);
    }
  }

  applySettingsToUI();
})();
