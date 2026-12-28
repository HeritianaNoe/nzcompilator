    const symbols = ['', '⚪', '⚫'];
    const board = document.getElementById('board');
    for (let i = 0; i < 9; i++) {
      const cell = document.createElement('button');
      cell.onclick = () => nz.send({ cmd: 'click', i });
      board.append(cell);
    }
    const newGame = () => nz.send({
      cmd: 'new',
      depth: Number(document.getElementById('depth').value),
      first: Number(document.getElementById('first').value)
    });
    document.getElementById('new').onclick = newGame;
    nz.on(state => {
      [...board.children].forEach((cell, i) => {
        cell.textContent = symbols[state.cells[i]];
        cell.disabled = state.busy;
        cell.className = 'btn ' + (state.selected === i ? 'btn-warning'
          : state.targets.includes(i) ? 'btn-outline-success' : 'btn-outline-secondary');
      });
      for (const id of ['new', 'depth', 'first']) document.getElementById(id).disabled = state.status.startsWith('Mieritreritra');
    });
    document.addEventListener('DOMContentLoaded', newGame);
  