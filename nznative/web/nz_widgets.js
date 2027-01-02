// Driver of nz.ui.widgets: applies the operations sent by NZ, sends events back.
(() => {
  const els = new Map(), ops = {}, user = {};
  const emit = (id, type, extra = {}) =>
    window.nz.send({ cmd: 'ev', id, type, value: '', checked: false, x: 0, y: 0, ...extra });
  const make = (tag, cls, text) => {
    const e = document.createElement(tag);
    if (cls) e.className = cls;
    if (text !== undefined) e.textContent = text;
    return e;
  };
  const byId = id => document.getElementById(id);
  // parent: "" (window), a layout id, or "id:slot" for a BorderBox
  const host = p => {
    const [id, slot] = String(p || '').split(':');
    const e = els.get(id);
    return (e && (slot ? e.slots?.[slot] : e.box)) || byId('nz-content');
  };
  const drop = id => {
    const old = els.get(id);
    if (!old) return;
    for (const [k, v] of els) if (k !== id && old.root.contains(v.root)) els.delete(k);
    old.root.remove(); els.delete(id);
  };
  // root: node to move/hide/remove; ctl: node holding the value; label: node holding the text; box: parent of children
  const add = (m, root, ctl = root, label = ctl, box = root) => {
    drop(m.id);
    els.set(m.id, { root, ctl, label, box });
    host(m.p).append(root);
  };
  const clickable = (node, id) => node.addEventListener('click', ev => { ev.preventDefault(); emit(id, 'click'); });

  // ---- layouts ----
  ops.box = m => add(m, make('div', m.value));
  ops.border = m => {
    const root = make('div', 'd-flex flex-column'), middle = make('div', 'd-flex flex-row flex-grow-1');
    const slots = { top: make('div'), left: make('div'), center: make('div', 'flex-grow-1'), right: make('div'), bottom: make('div') };
    middle.style.gap = 'inherit';
    middle.append(slots.left, slots.center, slots.right);
    root.append(slots.top, middle, slots.bottom);
    add(m, root);
    els.get(m.id).slots = slots;
  };
  ops.css = m => {
    const e = els.get(m.id);
    if (!e) return;
    // Bootstrap margin utilities are !important and would win over setMargin()
    if (/(^|;)\s*margin/i.test(m.value)) e.root.classList.remove('mb-1', 'mb-2', 'mb-3');
    e.root.style.cssText += ';' + m.value;
  };
  ops.combo = m => {
    const s = make('select', 'form-select');
    s.addEventListener('change', () => emit(m.id, 'change', { value: s.value }));
    add(m, s);
  };
  ops.listview = m => add(m, make('div', 'list-group'));
  ops.items = m => {
    const e = els.get(m.id);
    if (!e) return;
    const items = JSON.parse(m.value);
    if (e.ctl.tagName === 'SELECT') {
      e.ctl.replaceChildren(...items.map((text, i) => { const o = make('option', '', text); o.value = i; return o; }));
    } else {
      e.ctl.replaceChildren(...items.map((text, i) => {
        const b = make('button', 'list-group-item list-group-item-action', text); b.type = 'button';
        b.addEventListener('click', () => { select(m.id, i); emit(m.id, 'change', { value: String(i) }); });
        return b;
      }));
    }
    select(m.id, m.index);
  };
  const select = (id, index) => {
    const ctl = els.get(id)?.ctl;
    if (!ctl) return;
    if (ctl.tagName === 'SELECT') { ctl.selectedIndex = index; return; }
    ctl.dataset.index = index;
    [...ctl.children].forEach((b, i) => b.classList.toggle('active', i === index));
  };
  ops.select = m => select(m.id, m.index);

  ops.row = m => add(m, make('div', 'd-flex flex-wrap gap-2 align-items-end mb-2'));
  ops.column = m => add(m, make('div', 'd-flex flex-column gap-2 mb-2'));
  ops.panel = m => {
    const card = make('div', 'card mb-3'), title = make('div', 'card-header', m.text), body = make('div', 'card-body');
    card.append(title, body); add(m, card, card, title, body);
  };
  ops.label = m => add(m, make('div', 'mb-1', m.text));
  ops.heading = m => add(m, make('h4', 'mb-3', m.text));
  ops.button = m => {
    const b = make('button', 'btn btn-' + (m.style || 'primary'), m.text); b.type = 'button';
    clickable(b, m.id); add(m, b);
  };
  ops.textfield = m => {
    const box = make('div', 'mb-2'), label = make('label', 'form-label', m.text), input = make('input', 'form-control');
    input.id = 'nzc-' + m.id; label.htmlFor = input.id; input.placeholder = m.hint; input.value = m.value;
    input.addEventListener('change', () => emit(m.id, 'change', { value: input.value }));
    input.addEventListener('keydown', ev => { if (ev.key === 'Enter') emit(m.id, 'enter', { value: input.value }); });
    box.append(label, input); add(m, box, input, label);
  };
  const toggle = type => m => {
    const box = make('div', 'form-check'), input = make('input', 'form-check-input'), label = make('label', 'form-check-label', m.text);
    input.type = type; input.id = 'nzc-' + m.id; label.htmlFor = input.id; input.checked = m.checked;
    if (m.group) input.name = m.group;
    input.addEventListener('change', () => emit(m.id, 'change', { value: m.text, checked: input.checked }));
    box.append(input, label); add(m, box, input, label);
  };
  ops.checkbox = toggle('checkbox');
  ops.radio = toggle('radio');

  ops.menu = m => {
    drop(m.id);
    const li = make('div', 'dropdown'), head = make('button', 'btn btn-sm btn-light dropdown-toggle', m.text);
    const list = make('ul', 'dropdown-menu');
    head.type = 'button'; head.dataset.bsToggle = 'dropdown'; li.append(head, list);
    els.set(m.id, { root: li, ctl: head, label: head, box: list });
    byId('nz-menu').append(li);
  };
  ops.menuitem = m => {
    const li = make('li'), a = make('button', 'dropdown-item', m.text); a.type = 'button';
    clickable(a, m.id); li.append(a); drop(m.id);
    els.set(m.id, { root: li, ctl: a, label: a, box: li });
    els.get(m.p)?.box.append(li);
  };
  ops.menusep = m => {
    const li = make('li'); li.append(make('hr', 'dropdown-divider'));
    if (m.id) els.set(m.id, { root: li, ctl: li, label: li, box: li });
    els.get(m.p)?.box.append(li);
  };
  ops.tool = m => {
    const b = make('button', 'btn btn-sm btn-' + (m.style || 'outline-secondary'), m.text); b.type = 'button'; b.title = m.hint;
    clickable(b, m.id); drop(m.id); els.set(m.id, { root: b, ctl: b, label: b, box: b }); byId('nz-toolbar').append(b);
  };
  ops.toolsep = m => {
    const bar = make('div', 'vr');
    if (m.id) { drop(m.id); els.set(m.id, { root: bar, ctl: bar, label: bar, box: bar }); }
    byId('nz-toolbar').append(bar);
  };

  ops.dialog = m => {
    const wrap = make('div', 'modal fade'); wrap.tabIndex = -1;
    wrap.innerHTML = '<div class="modal-dialog modal-dialog-centered"><div class="modal-content">' +
      '<div class="modal-header"><h5 class="modal-title"></h5></div><div class="modal-body"><p></p></div><div class="modal-footer"></div></div></div>';
    wrap.querySelector('h5').textContent = m.title;
    wrap.querySelector('p').textContent = m.text;
    let input = null, answer = 'cancel';
    if (m.kind === 'prompt') { input = make('input', 'form-control'); input.value = m.value; wrap.querySelector('.modal-body').append(input); }
    const modal = new bootstrap.Modal(wrap, { backdrop: 'static' });
    const button = (text, cls, result) => {
      const b = make('button', 'btn ' + cls, text); b.type = 'button';
      b.onclick = () => { answer = result; modal.hide(); };
      wrap.querySelector('.modal-footer').append(b);
    };
    if (m.kind !== 'alert') button('Cancel', 'btn-secondary', 'cancel');
    button('OK', 'btn-primary', 'ok');
    // Bootstrap ignores hide() during the fade-in: enable the buttons once shown
    wrap.querySelectorAll('button').forEach(b => b.disabled = true);
    wrap.addEventListener('shown.bs.modal', () => { wrap.querySelectorAll('button').forEach(b => b.disabled = false); input?.focus(); });
    wrap.addEventListener('hidden.bs.modal', () => {
      emit(m.id, 'dialog', { value: input && answer === 'ok' ? input.value : answer, checked: answer === 'ok' });
      modal.dispose(); wrap.remove();
    });
    document.body.append(wrap); modal.show();
  };
  ops.toast = m => {
    const t = make('div', 'toast'), body = make('div', 'toast-body', m.text);
    t.append(body); byId('nz-toasts').append(t);
    t.addEventListener('hidden.bs.toast', () => t.remove());
    new bootstrap.Toast(t).show();
  };

  ops.image = m => { const i = make('img', 'img-fluid rounded mb-2'); i.src = m.src; if (m.width) i.width = m.width;
    i.addEventListener('error', () => emit(m.id, 'error', { value: i.getAttribute('src') })); clickable(i, m.id); add(m, i); };
  const media = tag => m => {
    const e = make(tag, 'd-block mb-2'); e.controls = true; e.src = m.src; e.style.maxWidth = '100%'; if (m.width) e.width = m.width;
    for (const type of ['play', 'pause', 'ended']) e.addEventListener(type, () => emit(m.id, type, { x: e.currentTime }));
    e.addEventListener('error', () => emit(m.id, 'error', { value: e.getAttribute('src') }));
    add(m, e);
  };
  ops.audio = media('audio');
  ops.video = media('video');
  ops.play = m => els.get(m.id)?.ctl.play()?.catch(err => emit(m.id, 'error', { value: String(err) }));
  ops.pause = m => els.get(m.id)?.ctl.pause();

  ops.text = m => { const e = els.get(m.id); if (e) e.label.textContent = m.value; };
  ops.value = m => { const e = els.get(m.id); if (e) e.ctl.value = m.value; };
  ops.check = m => { const e = els.get(m.id); if (e) e.ctl.checked = m.on; };
  ops.enable = m => { const e = els.get(m.id); if (e) e.ctl.disabled = !m.on; };
  ops.visible = m => els.get(m.id)?.root.classList.toggle('d-none', !m.on);
  ops.cls = m => { const e = els.get(m.id); if (e) m.value.split(' ').filter(Boolean).forEach(c => e.ctl.classList.toggle(c, m.on)); };
  ops.style = m => els.get(m.id)?.ctl.style.setProperty(m.name, m.value);
  ops.attr = m => { if (!/^on/i.test(m.name)) els.get(m.id)?.ctl.setAttribute(m.name, m.value); };
  ops.focus = m => els.get(m.id)?.ctl.focus();
  ops.remove = m => drop(m.id);
  ops.clear = m => { const e = els.get(m.id); for (const [k, v] of els) if (e && k !== m.id && e.box.contains(v.root)) els.delete(k); (e ? e.box : byId('nz-content')).replaceChildren(); if (!e) for (const [k, v] of els) if (!v.root.isConnected) els.delete(k); };
  ops.listen = m => els.get(m.id)?.ctl.addEventListener(m.name, ev => emit(m.id, m.name, { value: String(ev.target.value ?? ''), x: ev.offsetX || 0, y: ev.offsetY || 0 }));
  ops.theme = m => document.documentElement.setAttribute('data-bs-theme', m.value);

  // JavaScript <-> NZ
  const reply = (seq, value, checked = false) => window.nz.send({ cmd: 'reply', seq, value: String(value ?? ''), checked });
  const current = e => {
    const c = e.ctl;
    if (c.tagName === 'INPUT') return c.value;
    if (c.tagName === 'SELECT') return c.selectedIndex;
    if (c.dataset.index !== undefined) return c.dataset.index;
    return e.label.textContent;
  };
  ops.get = m => { const e = els.get(m.id); reply(m.seq, e ? current(e) : '', !!e?.ctl.checked); };
  ops.html = m => host(m.p).insertAdjacentHTML('beforeend', m.value);
  ops.js = m => { const s = make('script'); s.textContent = m.value; document.body.append(s); s.remove(); };
  ops.send = m => (user[m.name] || []).forEach(fn => fn(m.value));
  ops.call = async m => {
    try { reply(m.seq, await window.nzFunctions[m.name](m.value), true); }
    catch (err) { reply(m.seq, String(err)); }
  };
  window.nzFunctions = {};
  window.nz.register = (name, fn) => { window.nzFunctions[name] = fn; };
  window.nz.listen = (name, fn) => (user[name] ||= []).push(fn);
  window.nz.emit = (id, value = '') => emit(id, 'js', { value: typeof value === 'string' ? value : JSON.stringify(value) });
  window.nzGui = { ops, els, emit, host, add, make };
  window.nz.on(update => {
    for (const m of update.ops || []) {
      try { ops[m.op](m); } catch (err) { emit(m.id || '', 'error', { value: m.op + ': ' + err.message }); }
    }
  });
  addEventListener('DOMContentLoaded', () => emit('', 'ready'));
})();
