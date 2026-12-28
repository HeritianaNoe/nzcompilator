const board = document.getElementById('board');
let cells = '', moves = [], selected = -1;
const send = text => window.chrome && window.chrome.webview
  ? window.chrome.webview.postMessage(text)
  : window.webkit.messageHandlers.nz.postMessage(text);

function draw() {
  board.replaceChildren();
  for (let i = 0; i < 64; i++) {
    const cell = document.createElement('div');
    cell.className = 'cell' + ((Math.floor(i / 8) + i % 8) % 2 ? ' dark' : '');
    if (i === selected) cell.classList.add('selected');
    if (moves.some(([f, t]) => f === selected && t === i)) cell.classList.add('target');
    const v = cells[i];
    if ('xXoO'.includes(v)) {
      const piece = document.createElement('div');
      piece.className = 'piece ' + v.toLowerCase();
      piece.textContent = v === 'X' || v === 'O' ? '♛' : '';
      cell.appendChild(piece);
    }
    cell.onclick = () => {
      if (moves.some(([f, t]) => f === selected && t === i)) { send(selected + '-' + i); selected = -1; }
      else selected = moves.some(([f]) => f === i) ? i : -1;
      draw();
    };
    board.appendChild(cell);
  }
}

window.nz = {
  receive(text) {
    const [c, status, list] = text.split('|');
    cells = c;
    moves = list.split(',').filter(Boolean).map(m => m.split('-').map(Number));
    selected = -1;
    document.getElementById('status').textContent = status;
    draw();
  }
};
document.getElementById('new').onclick = () => send('new');
send('ready');
