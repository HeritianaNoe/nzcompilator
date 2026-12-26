/**
 * NZ UI SDK — client side (runs inside the native WebView)
 * Vanilla JS, no framework.
 *
 * Communication with NZ backend:
 *   window.nz.post(method, params) → Promise
 *   window.nz.on(event, handler)
 *   window.nz.emit(event, data)   (from native → JS)
 */
(function (global) {
  'use strict';

  const pending = new Map();
  let nextId = 1;
  const listeners = new Map();

  function post(method, params) {
    return new Promise((resolve, reject) => {
      const id = nextId++;
      pending.set(id, { resolve, reject });
      const msg = JSON.stringify({ id, method, params: params ?? null });
      if (global.chrome && global.chrome.webview && global.chrome.webview.postMessage) {
        // WebView2
        global.chrome.webview.postMessage(msg);
      } else if (global.webkit && global.webkit.messageHandlers && global.webkit.messageHandlers.nz) {
        // WKWebView
        global.webkit.messageHandlers.nz.postMessage(msg);
      } else if (global.nzNative && typeof global.nzNative.postMessage === 'function') {
        // WebKitGTK / generic
        global.nzNative.postMessage(msg);
      } else {
        // Fallback for browser testing
        console.warn('[nz-ui] no native bridge, method=', method);
        pending.delete(id);
        resolve(null);
      }
    });
  }

  function on(event, handler) {
    if (!listeners.has(event)) listeners.set(event, []);
    listeners.get(event).push(handler);
    return () => {
      const arr = listeners.get(event) || [];
      const i = arr.indexOf(handler);
      if (i >= 0) arr.splice(i, 1);
    };
  }

  function emit(event, data) {
    const arr = listeners.get(event) || [];
    for (const h of arr) {
      try { h(data); } catch (e) { console.error(e); }
    }
  }

  // Called by native host when a message arrives
  function __nzReceive(raw) {
    let msg;
    try { msg = typeof raw === 'string' ? JSON.parse(raw) : raw; }
    catch (e) { console.error('[nz-ui] bad JSON', raw); return; }

    if (msg.event) {
      emit(msg.event, msg.data);
      return;
    }
    if (msg.id != null && pending.has(msg.id)) {
      const { resolve, reject } = pending.get(msg.id);
      pending.delete(msg.id);
      if (msg.error) reject(new Error(msg.error.message || String(msg.error)));
      else resolve(msg.result);
    }
  }

  // ---------- High-level widget helpers ----------
  const UI = {
    post,
    on,
    emit,
    __nzReceive,

    /** Create a button that posts a command to NZ */
    button(id, label, onClickMethod) {
      const el = document.getElementById(id) || document.createElement('button');
      el.id = id;
      el.textContent = label;
      el.className = (el.className || '') + ' nz-btn';
      el.onclick = () => post(onClickMethod || 'button.click', { id });
      return el;
    },

    input(id, placeholder) {
      const el = document.getElementById(id) || document.createElement('input');
      el.id = id;
      el.placeholder = placeholder || '';
      el.className = (el.className || '') + ' nz-input';
      el.addEventListener('change', () => post('input.change', { id, value: el.value }));
      return el;
    },

    toast(message, ms = 2500) {
      let t = document.getElementById('nz-toast');
      if (!t) {
        t = document.createElement('div');
        t.id = 'nz-toast';
        t.className = 'nz-toast';
        document.body.appendChild(t);
      }
      t.textContent = message;
      t.classList.add('show');
      setTimeout(() => t.classList.remove('show'), ms);
    },

    /** Simple grid layout helper */
    grid(containerId, cols = 2) {
      const el = document.getElementById(containerId);
      if (el) {
        el.style.display = 'grid';
        el.style.gridTemplateColumns = `repeat(${cols}, 1fr)`;
        el.style.gap = '12px';
      }
      return el;
    }
  };

  global.nz = UI;
  global.__nzReceive = __nzReceive; // some hosts call this directly

  // WebView2 style
  if (global.chrome && global.chrome.webview) {
    global.chrome.webview.addEventListener('message', (e) => __nzReceive(e.data));
  }

  console.log('[nz-ui] ready');
})(typeof window !== 'undefined' ? window : globalThis);
