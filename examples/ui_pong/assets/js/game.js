const c=document.getElementById('c'),x=c.getContext('2d');let py=180,ay=180,bx=400,by=230,vx=5,vy=3,ps=0,as=0,run=true,keys={};const ph=100,bh=9;
function start(){py=ay=180;bx=400;by=230;vx=Math.random()<.5?5:-5;vy=3;ps=as=0;run=true;score()}
function score(){document.getElementById('score').textContent=ps+' : '+as}
onkeydown=e=>{if(e.key.startsWith('Arrow'))e.preventDefault();keys[e.key.toLowerCase()]=true};onkeyup=e=>keys[e.key.toLowerCase()]=false;
function predict(){if(vx<=0)return by;let t=(735-bx)/vx,y=by+vy*t;while(y<0||y>460)y=y<0?-y:920-y;return y}
function step(){if(run){if(keys.w||keys.arrowup)py-=7;if(keys.s||keys.arrowdown)py+=7;py=Math.max(0,Math.min(360,py));let target=predict()-ph/2,rate=+document.getElementById('level').value;ay+=Math.max(-6,Math.min(6,(target-ay)*rate*8));ay=Math.max(0,Math.min(360,ay));bx+=vx;by+=vy;if(by<bh||by>460-bh)vy=-vy;if(bx<52&&by>py&&by<py+ph){vx=Math.abs(vx)*1.04;vy+=((by-(py+ph/2))/50)}if(bx>738&&by>ay&&by<ay+ph){vx=-Math.abs(vx)*1.04;vy+=((by-(ay+ph/2))/50)}if(bx<0){as++;serve(1)}if(bx>800){ps++;serve(-1)}score()}x.clearRect(0,0,800,460);x.strokeStyle='#355064';x.setLineDash([9,12]);x.beginPath();x.moveTo(400,0);x.lineTo(400,460);x.stroke();x.setLineDash([]);x.fillStyle='#00d1b2';x.fillRect(30,py,12,ph);x.fillStyle='#ffca64';x.fillRect(758,ay,12,ph);x.fillStyle='white';x.beginPath();x.arc(bx,by,bh,0,Math.PI*2);x.fill();}
function serve(dir){bx=400;by=230;vx=5*dir;vy=(Math.random()*4-2)||2}
function toggle(){run=!run}
let last=performance.now(),acc=0;
function frame(now){acc=Math.min(acc+now-last,100);last=now;while(acc>=1000/60){step();acc-=1000/60}requestAnimationFrame(frame)}
requestAnimationFrame(frame);
