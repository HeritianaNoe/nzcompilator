let b,score=0,timer=null;const $=id=>document.getElementById(id);
function reset(){stopAI();b=Array(16).fill(0);score=0;spawn();spawn();draw();$('status').textContent='New game';}
function spawn(){let e=b.map((v,i)=>v? -1:i).filter(i=>i>=0);if(e.length)b[e[Math.floor(Math.random()*e.length)]]=Math.random()<.9?2:4}
function draw(){ $('board').innerHTML='';b.forEach(v=>{let d=document.createElement('div');d.className='tile v'+v;d.textContent=v||'';$('board').appendChild(d)});$('score').textContent=score;}
function slideLine(a){let x=a.filter(v=>v),out=[],gain=0;for(let i=0;i<x.length;i++){if(x[i]===x[i+1]){out.push(x[i]*2);gain+=x[i]*2;i++}else out.push(x[i])}while(out.length<4)out.push(0);return {line:out,gain}}
function move(dir,board=b){let n=board.slice(),gain=0;for(let k=0;k<4;k++){let ids=[];for(let j=0;j<4;j++){let r,c;if(dir==='L'){r=k;c=j}else if(dir==='R'){r=k;c=3-j}else if(dir==='U'){r=j;c=k}else{r=3-j;c=k}ids.push(r*4+c)}let res=slideLine(ids.map(i=>board[i]));gain+=res.gain;ids.forEach((id,j)=>n[id]=res.line[j])}return {board:n,gain,changed:n.some((v,i)=>v!==board[i])}}
function apply(d){let m=move(d);if(!m.changed)return false;b=m.board;score+=m.gain;spawn();draw();if(!movesLeft())$('status').textContent='Game over — start a new game';return true}
function movesLeft(){return ['L','R','U','D'].some(d=>move(d).changed)}
function evaluate(x){let empty=x.filter(v=>!v).length;let vals=x.map(v=>v?Math.log2(v):0);let smooth=0,mono=0;for(let r=0;r<4;r++)for(let c=0;c<4;c++){let i=r*4+c;if(c<3&&x[i]&&x[i+1])smooth-=Math.abs(vals[i]-vals[i+1]);if(r<3&&x[i]&&x[i+4])smooth-=Math.abs(vals[i]-vals[i+4])}let max=Math.max(...x);return empty*270+smooth*13+Math.log2(max||1)*22}
function expecti(x,depth,chance){if(depth===0)return evaluate(x);let empty=x.map((v,i)=>v? -1:i).filter(i=>i>=0);if(chance){if(!empty.length)return expecti(x,depth-1,false);let sum=0;for(let i of empty){for(let [v,p] of [[2,.9],[4,.1]]){let n=x.slice();n[i]=v;sum+=p*expecti(n,depth-1,false)}}return sum/empty.length}let best=-Infinity;for(let d of ['L','R','U','D']){let m=move(d,x);if(m.changed)best=Math.max(best,expecti(m.board,depth-1,true))}return best===-Infinity?evaluate(x):best}
function aiMove(){let best=-Infinity,choice=null;for(let d of ['L','R','U','D']){let m=move(d);if(m.changed){let val=expecti(m.board,3,true);if(val>best){best=val;choice=d}}}if(choice)apply(choice)}
function autoAI(){if(timer)return;timer=setInterval(()=>{if(!movesLeft()){stopAI();return}aiMove()},120)}
function stopAI(){if(timer)clearInterval(timer);timer=null}
document.addEventListener('keydown',e=>{let d={ArrowLeft:'L',a:'L',ArrowRight:'R',d:'R',ArrowUp:'U',w:'U',ArrowDown:'D',s:'D'}[e.key];if(d){e.preventDefault();apply(d)}});reset();
