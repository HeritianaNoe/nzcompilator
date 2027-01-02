// Driver of nz.ui.paint (Konva).
(() => {
  const { ops, emit, add, make } = window.nzGui;
  const canvases = new Map(), shapes = new Map();
  const kinds = { rect: 'Rect', circle: 'Circle', ellipse: 'Ellipse', line: 'Line', arrow: 'Arrow', text: 'Text',
    star: 'Star', polygon: 'RegularPolygon', image: 'Image' };
  const pointer = c => c.stage.getPointerPosition() || { x: 0, y: 0 };
  ops['p.create'] = m => {
    const box = make('div', 'border rounded bg-white mb-2 d-inline-block align-self-start');
    add(m, box);
    const stage = new Konva.Stage({ container: box, width: m.w, height: m.h });
    const layer = new Konva.Layer(); stage.add(layer);
    const c = { id: m.id, stage, layer, pen: null, stroke: null };
    canvases.set(m.id, c);
    stage.on('click tap', ev => { if (ev.target === stage) emit(m.id, 'click', pointer(c)); });
    stage.on('mousedown touchstart', () => {
      if (!c.pen) return;
      const p = pointer(c);
      c.stroke = new Konva.Line({ points: [p.x, p.y, p.x, p.y], stroke: c.pen.color, strokeWidth: c.pen.width, lineCap: 'round', lineJoin: 'round', listening: false });
      layer.add(c.stroke);
    });
    stage.on('mousemove touchmove', () => { if (c.stroke) { const p = pointer(c); c.stroke.points([...c.stroke.points(), p.x, p.y]); } });
    stage.on('mouseup touchend mouseleave', () => { if (c.stroke) { c.stroke = null; emit(m.id, 'stroke', pointer(c)); } });
  };
  const remove = id => { shapes.get(id)?.node.destroy(); shapes.delete(id); };
  ops['p.shape'] = m => {
    const c = canvases.get(m.c);
    if (!c) return;
    remove(m.id);
    const { src, ...attrs } = m.attrs;
    const node = new Konva[kinds[m.kind]](attrs);
    if (src) { const img = new Image(); img.onload = () => { node.image(img); c.layer.batchDraw(); };
      img.onerror = () => emit(m.id, 'error', { value: src }); img.src = src; }
    for (const type of ['click', 'dblclick']) node.on(type, () => emit(m.id, type, { x: node.x(), y: node.y() }));
    node.on('tap', () => emit(m.id, 'click', { x: node.x(), y: node.y() }));
    node.on('dragend', () => emit(m.id, 'dragend', { x: node.x(), y: node.y() }));
    c.layer.add(node); shapes.set(m.id, { node, c: m.c });
  };
  ops['p.set'] = m => shapes.get(m.id)?.node.setAttrs(m.attrs);
  ops['p.move'] = m => shapes.get(m.id)?.node.to({ x: m.x, y: m.y, duration: m.seconds, onFinish: () => emit(m.id, 'moved', { x: m.x, y: m.y }) });
  ops['p.top'] = m => shapes.get(m.id)?.node.moveToTop();
  ops['p.remove'] = m => remove(m.id);
  ops['p.clear'] = m => { const c = canvases.get(m.id); if (!c) return; for (const [k, v] of shapes) if (v.c === m.id) shapes.delete(k); c.layer.destroyChildren(); };
  ops['p.pen'] = m => { const c = canvases.get(m.id); if (c) c.pen = m.on ? { color: m.color, width: m.width } : null; };
  ops['p.export'] = m => window.nz.send({ cmd: 'reply', seq: m.seq, value: canvases.get(m.id)?.stage.toDataURL() ?? '', checked: canvases.has(m.id) });
})();
