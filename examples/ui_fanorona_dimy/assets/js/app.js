    const at = n => 10 + n * 20;
    const svg = document.querySelector('#board svg');
    const line = (r1, c1, r2, c2) => svg.insertAdjacentHTML('beforeend',
      `<line x1="${at(c1)}" y1="${at(r1)}" x2="${at(c2)}" y2="${at(r2)}"/>`);
    const cells = [];
    for (let r = 0; r < 5; r++) {
      for (let c = 0; c < 5; c++) {
        if (c < 4) line(r, c, r, c + 1);
        if (r < 4) line(r, c, r + 1, c);
        if (r < 4 && c < 4) (r + c) % 2 ? line(r, c + 1, r + 1, c) : line(r, c, r + 1, c + 1);
        const b = document.createElement('button');
        b.style.left = at(c) + '%';
        b.style.top = at(r) + '%';
        const i = r * 5 + c;
        b.onclick = () => nz.send({ cmd: 'click', i });
        cells.push(b);
        document.getElementById('board').append(b);
      }
    }
    const byId = id => document.getElementById(id);
    const newGame = () => nz.send({ cmd: 'new', depth: Number(byId('depth').value), first: Number(byId('first').value) });
    byId('new').onclick = newGame;
    byId('stop').onclick = () => nz.send({ cmd: 'stop' });
    nz.on(s => {
      cells.forEach((b, i) => {
        b.className = ['', 'w', 'b'][s.cells[i]];
        if (s.targets.includes(i)) b.classList.add('target');
        if (s.selected === i) b.classList.add('selected');
        if (s.choices.includes(i)) b.classList.add('choice');
        b.disabled = s.busy || s.over;
      });
      byId('stop').classList.toggle('invisible', !s.chain);
      for (const id of ['new', 'depth', 'first']) byId(id).disabled = s.busy;
    });
    document.addEventListener('DOMContentLoaded', newGame);
  