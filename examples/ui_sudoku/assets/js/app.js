    const byId = id => document.getElementById(id);
    let selected = -1, state = null;
    const cells = [];
    const draw = () => cells.forEach((b, i) => {
      b.textContent = state.cells[i] || '';
      b.className = state.given[i] ? 'given' : '';
      if (state.wrong.includes(i)) b.classList.add('wrong');
      if (selected === i) b.classList.add('selected');
    });
    for (let i = 0; i < 81; i++) {
      const b = document.createElement('button');
      b.onclick = () => { selected = i; draw(); };
      cells.push(b);
      byId('grid').append(b);
    }
    const put = v => { if (selected >= 0) nz.send({ cmd: 'set', i: selected, v }); };
    for (let v = 0; v <= 9; v++) {
      const b = document.createElement('button');
      b.className = 'btn btn-outline-dark';
      b.textContent = v || '⌫';
      b.onclick = () => put(v);
      byId('pad').append(b);
    }
    document.addEventListener('keydown', e => {
      if (/^[1-9]$/.test(e.key)) put(Number(e.key));
      else if (['0', 'Backspace', 'Delete'].includes(e.key)) put(0);
    });
    const newGame = () => { selected = -1; nz.send({ cmd: 'new', holes: Number(byId('holes').value) }); };
    byId('new').onclick = newGame;
    byId('hint').onclick = () => nz.send({ cmd: 'hint', i: selected });
    byId('check').onclick = () => nz.send({ cmd: 'check' });
    byId('solve').onclick = () => nz.send({ cmd: 'solve' });
    nz.on(s => {
      state = s;
      draw();
      for (const id of ['new', 'holes', 'hint', 'check', 'solve']) byId(id).disabled = s.busy;
    });
    document.addEventListener('DOMContentLoaded', newGame);
  