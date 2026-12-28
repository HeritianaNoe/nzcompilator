    const COLS = 9, ROWS = 5, TOTAL = 45;
    const atX = c => 10 + c * 20;
    const atY = r => 10 + r * 20;

    const state = {
      cells: [], targets: [], choices: [],
      selected: -1, chain: false, busy: false, over: false,
      status: '', human: -1, whiteCount: 22, blackCount: 22
    };

    const svg = document.querySelector('#board svg');
    function line(r1, c1, r2, c2) {
      svg.insertAdjacentHTML('beforeend',
        `<line x1="${atX(c1)}" y1="${atY(r1)}" x2="${atX(c2)}" y2="${atY(r2)}"
               stroke="#EFDCC0" stroke-width="0.55" stroke-linecap="round"/>`);
    }
    for (let r = 0; r < ROWS; r++) {
      for (let c = 0; c < COLS; c++) {
        if (c < COLS - 1) line(r, c, r, c + 1);
        if (r < ROWS - 1) line(r, c, r + 1, c);
        if ((r + c) % 2 === 0) {
          if (r < ROWS - 1 && c < COLS - 1) line(r, c, r + 1, c + 1);
          if (r < ROWS - 1 && c > 0) line(r, c, r + 1, c - 1);
        }
      }
    }
    for (let r = 0; r < ROWS; r++) {
      for (let c = 0; c < COLS; c++) {
        if ((r + c) % 2 === 0) {
          svg.insertAdjacentHTML('beforeend',
            `<circle cx="${atX(c)}" cy="${atY(r)}" r="1.15" fill="#FFE082" opacity="0.85"/>`);
        }
      }
    }

    const cells = [];
    for (let r = 0; r < ROWS; r++) {
      for (let c = 0; c < COLS; c++) {
        const b = document.createElement('button');
        b.style.left = (atX(c) / 180 * 100) + '%';
        b.style.top  = (atY(r) / 100 * 100) + '%';
        const i = r * COLS + c;
        const dot = document.createElement('div');
        dot.className = 'dot';
        b.appendChild(dot);
        b.onclick = () => {
          if (state.busy || state.over) return;
          nz.send({ cmd: 'click', i });
        };
        cells.push(b);
        document.getElementById('board').appendChild(b);
      }
    }

    // Default: olona = O (mainty), depth 3 — tsy misy page home intsony
    document.getElementById('btnRestart').onclick = () => {
      nz.send({ cmd: 'new', first: 2, depth: 3 });
    };
    document.getElementById('btnStop').onclick = () => nz.send({ cmd: 'stop' });

    function render() {
      document.getElementById('status').textContent = state.status || '';
      document.getElementById('board').classList.toggle('busy', !!state.busy);

      const stop = document.getElementById('btnStop');
      stop.disabled = !state.chain || state.busy || state.over;
      stop.classList.toggle('stop-on', !!state.chain && !state.busy && !state.over);

      document.getElementById('scWhite').textContent =
        state.whiteCount != null ? state.whiteCount : '–';
      document.getElementById('scBlack').textContent =
        state.blackCount != null ? state.blackCount : '–';

      const humanIsWhite = state.human === 1;
      const cpuThinking = !!state.busy;
      let whiteActive = false, blackActive = false;
      if (!state.over) {
        if (cpuThinking) {
          whiteActive = !humanIsWhite;
          blackActive = humanIsWhite;
        } else {
          whiteActive = humanIsWhite;
          blackActive = !humanIsWhite;
        }
      }
      document.getElementById('pWhite').classList.toggle('active', whiteActive);
      document.getElementById('pBlack').classList.toggle('active', blackActive);

      const avW = document.getElementById('avWhite');
      const avB = document.getElementById('avBlack');
      avW.innerHTML = '';
      avB.innerHTML = '';
      if (cpuThinking && !humanIsWhite) {
        const sp = document.createElement('div'); sp.className = 'spinner'; avW.appendChild(sp);
      } else {
        avW.textContent = humanIsWhite ? '👤' : '🤖';
      }
      if (cpuThinking && humanIsWhite) {
        const sp = document.createElement('div'); sp.className = 'spinner'; avB.appendChild(sp);
      } else {
        avB.textContent = humanIsWhite ? '🤖' : '👤';
      }
      document.getElementById('lbWhite').textContent = humanIsWhite ? 'Ianao' : 'AI';
      document.getElementById('lbBlack').textContent = humanIsWhite ? 'AI' : 'Ianao';

      cells.forEach((b, i) => {
        let cls = '';
        const v = state.cells[i];
        if (v === 1) cls = 'w';
        else if (v === -1) cls = 'b';
        b.className = cls;
        if (state.targets && state.targets.indexOf(i) >= 0) b.classList.add('target');
        if (state.selected === i) b.classList.add('selected');
        if (state.choices && state.choices.indexOf(i) >= 0) b.classList.add('choice');
        b.disabled = !!(state.busy || state.over);
      });
    }

    nz.on(s => {
      Object.assign(state, s);
      render();
    });

    state.cells = Array(TOTAL).fill(0);
    render();

    // Atombohy avy hatrany (default: olona mainty, depth 3)
    nz.send({ cmd: 'new', first: 2, depth: 3 });
