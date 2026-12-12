// SPDX-License-Identifier: Apache-2.0
// A chat with Claude inside a page, on the visitor's own Anthropic API key. The key stays in this browser
// (localStorage) and goes only to api.anthropic.com, straight from the browser: no server of ours in between, and
// what it costs is on the visitor's own Anthropic account. The page gives the system prompt and, if it wants Claude
// to act, tools: functions of the page that Claude calls (write the code, build, install, talk to the device).
//
//   import { chat } from './chat.js';
//   chat(element, { system: async () => text, tools: [{ name, description, input_schema, run: async (input) => text }],
//                   intro: 'what to ask', placeholder: '…' });
//
// anthropic.js beside it is the Anthropic TypeScript SDK as one module (tools/chat/build.sh).
import { Anthropic } from './anthropic.js';

const KEY = 'craft-anthropic-key', MODEL = 'craft-anthropic-model';
const MODELS = [['claude-opus-5-5', 'Claude Opus 5.5'], ['claude-sonnet-5-5', 'Claude Sonnet 5.5'], ['claude-haiku-5-5', 'Claude Haiku 5.5']];
// Server-side refusal fallback: these models take it, Haiku has none
const FALLBACK = new Set(['claude-opus-5-5', 'claude-sonnet-5-5']);
const MAX_TURNS = 40;

const css = `
.cc { display: flex; flex-direction: column; height: 100%; min-height: 0; font-size: 15px; }
.cc-msgs { flex: 1; overflow: auto; min-height: 0; padding: 4px 0; }
.cc-msg { margin: 10px 0; line-height: 1.45; overflow-wrap: anywhere; }
.cc-msg p { margin: 6px 0; }
.cc-me { background: var(--code, #efede6); border-radius: 10px; padding: 8px 11px; white-space: pre-wrap; }
.cc-msg pre { background: var(--code, #efede6); padding: 8px 10px; border-radius: 8px; overflow: auto; white-space: pre;
  font: 12.5px/1.45 ui-monospace, "SF Mono", Menlo, Consolas, monospace; margin: 6px 0; }
.cc-msg code { background: var(--code, #efede6); padding: 1px 4px; border-radius: 4px; font: 13px ui-monospace, Menlo, Consolas, monospace; }
.cc-tool { color: var(--muted, #6b6f73); font: 12.5px/1.4 ui-monospace, Menlo, Consolas, monospace; margin: 4px 0; white-space: pre-wrap; }
.cc-tool.err { color: var(--err, #b3261e); }
.cc-note { color: var(--muted, #6b6f73); font-size: 13.5px; }
.cc-note.err { color: var(--err, #b3261e); }
.cc-form { display: flex; gap: 6px; padding-top: 8px; border-top: 1px solid var(--line, #dcd9d0); }
.cc-form textarea { flex: 1; min-width: 0; resize: none; font: inherit; font-size: 15px; padding: 7px 9px; border-radius: 8px;
  border: 1px solid var(--line, #dcd9d0); background: var(--panel, #fff); color: inherit; height: 64px; }
.cc-bar { display: flex; gap: 6px; align-items: center; flex-wrap: wrap; padding-bottom: 6px; font-size: 13.5px; }
.cc-bar .grow { flex: 1; }
.cc-bar select, .cc-bar button { font-size: 13px; padding: 4px 8px; }
.cc-key input { width: 100%; font: 14px ui-monospace, Menlo, Consolas, monospace; padding: 7px 9px; border-radius: 8px;
  border: 1px solid var(--line, #dcd9d0); background: var(--panel, #fff); color: inherit; margin: 6px 0; }
.cc-key p { margin: 6px 0; }
`;

const el = (tag, cls, text) => { const e = document.createElement(tag); if (cls) e.className = cls; if (text != null) e.textContent = text; return e; };

// Markdown enough for chat answers, built as DOM (never innerHTML from the model): code blocks, `code`, **bold**,
// https links (opened in a new tab)
function render(box, text) {
  box.replaceChildren();
  const parts = text.split(/^```[^\n]*\n?/m);
  parts.forEach((part, i) => {
    if (i % 2) { box.append(el('pre', null, part.replace(/\n$/, ''))); return; }
    for (const para of part.split(/\n{2,}/)) {
      if (!para.trim()) continue;
      const p = el('p');
      para.split(/(`[^`\n]+`|\*\*[^*\n]+\*\*|https:\/\/[^\s<>()]*[^\s<>().,;:!?'"])/).forEach((s) => {
        if (/^`.+`$/.test(s)) p.append(el('code', null, s.slice(1, -1)));
        else if (/^\*\*.+\*\*$/.test(s)) p.append(el('b', null, s.slice(2, -2)));
        else if (/^https:\/\//.test(s)) { const a = el('a', null, s); a.href = s; a.target = '_blank'; a.rel = 'noopener noreferrer'; p.append(a); }
        else p.append(s);
      });
      p.style.whiteSpace = 'pre-wrap';
      box.append(p);
    }
  });
}

// The tool's input as Claude wrote it, checked against the tool's schema before the tool runs: with input streamed
// as it is written, a cut-off input can parse and still be wrong.
function invalid(tool, input) {
  const s = tool.input_schema || {};
  if (!input || typeof input !== 'object' || Array.isArray(input)) return 'the input is not an object';
  for (const k of s.required || []) if (!(k in input)) return `${k} is missing`;
  for (const [k, v] of Object.entries(input)) {
    const p = (s.properties || {})[k];
    if (!p) return `${k} is not an input of ${tool.name}`;
    if (p.type === 'string' && typeof v !== 'string') return `${k} must be text`;
    if (p.type === 'integer' && !Number.isInteger(v)) return `${k} must be a whole number`;
  }
  return null;
}

export function chat(root, { system, tools = [], intro = '', placeholder = 'Ask…', effort = 'medium' }) {
  if (!document.getElementById('cc-style')) { const s = el('style', null, css); s.id = 'cc-style'; document.head.append(s); }
  const box = el('div', 'cc'), bar = el('div', 'cc-bar'), msgs = el('div', 'cc-msgs'), form = el('form', 'cc-form');
  const model = el('select'); for (const [v, t] of MODELS) model.append(new Option(t, v));
  model.value = localStorage.getItem(MODEL) || MODELS[0][0];
  model.onchange = () => localStorage.setItem(MODEL, model.value);
  model.title = 'The model answers on your key: Opus is the most capable, Haiku the cheapest';
  const clear = el('button', null, 'New chat'), keyBtn = el('button', null, 'Key');
  clear.type = keyBtn.type = 'button';
  bar.append(model, el('span', 'grow'), clear, keyBtn);
  const input = el('textarea'); input.placeholder = placeholder;
  const send = el('button', 'primary', 'Send');
  form.append(input, send);
  box.append(bar, msgs, form);
  root.replaceChildren(box);

  let messages = [], sys = null, running = null;
  const defs = tools.map(({ run, ...d }) => ({ ...d, eager_input_streaming: true }));
  const byName = new Map(tools.map((t) => [t.name, t]));
  const scroll = () => { msgs.scrollTop = msgs.scrollHeight; };
  const note = (text, err) => { msgs.append(el('div', 'cc-note' + (err ? ' err' : ''), text)); scroll(); };
  const welcome = () => { msgs.replaceChildren(); if (intro) note(intro); };

  function askKey(why) {
    const k = el('div', 'cc-key'), f = el('form'), i = el('input'), save = el('button', 'primary', 'Use this key');
    i.type = 'password'; i.placeholder = 'sk-ant-…'; i.autocomplete = 'off'; i.value = localStorage.getItem(KEY) || '';
    const forget = el('button', null, 'Forget the key'); forget.type = 'button';
    forget.onclick = () => { localStorage.removeItem(KEY); i.value = ''; i.focus(); };
    const p1 = el('p', null, why || 'The chat runs on your own Anthropic API key. ');
    const a = el('a', null, 'console.anthropic.com'); a.href = 'https://console.anthropic.com/settings/keys'; a.target = '_blank'; a.rel = 'noopener';
    p1.append('Make one at ', a, ' (API keys) and paste it here.');
    const p2 = el('p', 'cc-note', 'It is kept in this browser only and sent only to api.anthropic.com, straight from this page: '
      + 'nothing passes through a server of ours. What you ask is billed to your Anthropic account.');
    f.append(i, el('div', 'cc-bar', null)); f.lastChild.append(save, forget);
    f.onsubmit = (ev) => { ev.preventDefault(); const v = i.value.trim(); if (!v) return; localStorage.setItem(KEY, v); welcome(); input.focus(); };
    k.append(p1, f, p2);
    msgs.replaceChildren(k); i.focus();
  }
  keyBtn.onclick = () => askKey();
  clear.onclick = () => { if (running) running.abort(); messages = []; welcome(); };
  input.onkeydown = (ev) => { if (ev.key === 'Enter' && !ev.shiftKey && !ev.isComposing) { ev.preventDefault(); form.requestSubmit(); } };
  form.onsubmit = (ev) => {
    ev.preventDefault();
    if (running) { running.abort(); return; }
    const text = input.value.trim();
    if (!text) return;
    if (!localStorage.getItem(KEY)) return askKey();
    input.value = '';
    if (msgs.querySelector('.cc-key')) welcome();
    msgs.append(el('div', 'cc-msg cc-me', text)); scroll();
    messages.push({ role: 'user', content: text });
    converse().catch((e) => note(e.message, true));
  };
  if (localStorage.getItem(KEY)) welcome(); else askKey();

  async function converse() {
    const client = new Anthropic({ apiKey: localStorage.getItem(KEY), dangerouslyAllowBrowser: true });
    send.textContent = 'Stop';
    try {
      if (sys == null) sys = await system();
      for (let turn = 0; turn < MAX_TURNS; turn++) {
        const params = {
          model: model.value, max_tokens: 64000,
          system: [{ type: 'text', text: sys }],
          messages,
          thinking: { type: 'adaptive' },
          output_config: { effort },
          cache_control: { type: 'ephemeral' },
        };
        if (defs.length) params.tools = defs;
        if (FALLBACK.has(model.value)) { params.betas = ['server-side-fallback-2026-07-01']; params.fallbacks = 'default'; }
        const thinking = el('div', 'cc-note', 'thinking…'); msgs.append(thinking); scroll();
        let current = null, text = '';
        const pending = new Map();   // tool_use id -> its line, written over with the result
        const stream = running = client.beta.messages.stream(params);
        stream.on('streamEvent', (ev) => {
          if (ev.type === 'content_block_start') {
            if (ev.content_block.type === 'text') { thinking.remove(); current = el('div', 'cc-msg'); text = ''; msgs.append(current); }
            else if (ev.content_block.type === 'tool_use') {
              thinking.remove(); current = null;
              const line = el('div', 'cc-tool', `→ ${ev.content_block.name}…`); pending.set(ev.content_block.id, line); msgs.append(line);
            }
            scroll();
          } else if (ev.type === 'content_block_delta' && ev.delta.type === 'text_delta' && current) {
            text += ev.delta.text; render(current, text); scroll();
          }
        });
        let msg;
        try { msg = await stream.finalMessage(); }
        catch (e) {
          thinking.remove();
          if (e instanceof Anthropic.APIUserAbortError) { note('stopped'); return; }
          if (e instanceof Anthropic.AuthenticationError) { askKey('That key was not accepted (' + e.message + '). '); return; }
          if (e instanceof Anthropic.PermissionDeniedError) { note('Your key may not use this model: ' + e.message, true); return; }
          if (e instanceof Anthropic.RateLimitError) { note('Too many requests on your key for now: try again in a moment.', true); return; }
          if (e instanceof Anthropic.APIConnectionError) { note('Cannot reach api.anthropic.com: ' + e.message, true); return; }
          if (e instanceof Anthropic.APIError) { note(`Anthropic API: ${e.message}`, true); return; }
          throw e;
        }
        thinking.remove();
        messages.push({ role: 'assistant', content: msg.content });
        if (msg.stop_reason === 'refusal') { note('Claude declined to answer that.', true); return; }
        const uses = msg.content.filter((b) => b.type === 'tool_use');
        if (!uses.length) { if (msg.stop_reason === 'max_tokens') note('(the answer was cut off at its length limit)'); return; }
        // Every tool call gets its result, even when it is not run, or the conversation could not go on
        const cut = msg.stop_reason === 'max_tokens';
        const results = [];
        for (const use of uses) {
          const tool = byName.get(use.name);
          let out, err = false;
          const why = cut ? 'the input was cut off at the length limit' : !tool ? 'no such tool' : invalid(tool, use.input);
          if (why) { out = `not run: ${why}`; err = true; }
          else {
            try { out = String(await tool.run(use.input)); }
            catch (e) { out = e.message || String(e); err = true; }
          }
          const first = out.split('\n').find((l) => l.trim()) || '';
          const line = pending.get(use.id) || msgs.appendChild(el('div'));
          line.className = 'cc-tool' + (err ? ' err' : ''); line.textContent = `${use.name}: ${first.slice(0, 160)}`; scroll();
          results.push({ type: 'tool_result', tool_use_id: use.id, content: out || '(nothing)', ...(err ? { is_error: true } : {}) });
        }
        messages.push({ role: 'user', content: results });
        if (cut) { note('(stopped: a tool call was cut off at the length limit)', true); return; }
        if (running && running.controller.signal.aborted) { note('stopped'); return; }
      }
      note(`(stopped after ${MAX_TURNS} steps: say “go on” to continue)`);
    } finally { running = null; send.textContent = 'Send'; }
  }
  return { focus: () => input.focus() };
}
