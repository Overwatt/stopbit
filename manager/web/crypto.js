"use strict";
/* ---- SHA-256 / HMAC / PBKDF2 (crypto.subtle needs HTTPS) ---- */
const K=new Uint32Array(64),IV=new Uint32Array(8);
{let n=0;for(let p=2;n<64;p++){let q=1;for(let d=2;d*d<=p;d++)if(p%d===0){q=0;break}
 if(!q)continue;const f=x=>(x-Math.floor(x))*4294967296;if(n<8)IV[n]=f(Math.sqrt(p));K[n++]=f(Math.cbrt(p))}}
const W=new Uint32Array(64);
function block(h,d,o){let i;for(i=0;i<16;i++)W[i]=d[o+4*i]<<24|d[o+4*i+1]<<16|d[o+4*i+2]<<8|d[o+4*i+3];
 for(;i<64;i++){const a=W[i-15],b=W[i-2];W[i]=W[i-16]+W[i-7]+((a>>>7|a<<25)^(a>>>18|a<<14)^a>>>3)+((b>>>17|b<<15)^(b>>>19|b<<13)^b>>>10)}
 let [a,b,c,e,f,g,j,k]=h;
 for(i=0;i<64;i++){const t=k+((f>>>6|f<<26)^(f>>>11|f<<21)^(f>>>25|f<<7))+(f&g^~f&j)+K[i]+W[i]|0,
  u=((a>>>2|a<<30)^(a>>>13|a<<19)^(a>>>22|a<<10))+(a&b^a&c^b&c)|0;k=j;j=g;g=f;f=e+t|0;e=c;c=b;b=a;a=t+u|0}
 h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=e;h[4]+=f;h[5]+=g;h[6]+=j;h[7]+=k}
function sha(m){const n=m.length,d=new Uint8Array((n+72>>6)<<6);d.set(m);d[n]=128;
 new DataView(d.buffer).setUint32(d.length-4,n*8);const h=IV.slice();for(let o=0;o<d.length;o+=64)block(h,d,o);
 const r=new Uint8Array(32),v=new DataView(r.buffer);h.forEach((x,i)=>v.setUint32(4*i,x));return r}
const cat=(a,b)=>{const r=new Uint8Array(a.length+b.length);r.set(a);r.set(b,a.length);return r},
 utf=s=>new TextEncoder().encode(s),hex=b=>Array.from(b,x=>x.toString(16).padStart(2,"0")).join(""),
 unhex=s=>Uint8Array.from(s.match(/../g)||[],x=>parseInt(x,16));
function hmac(key,msg){if(key.length>64)key=sha(key);const k=new Uint8Array(64);k.set(key);
 return sha(cat(k.map(x=>x^0x5c),sha(cat(k.map(x=>x^0x36),msg))))}
function pbkdf2(pw,salt,n){let u=hmac(pw,cat(salt,Uint8Array.of(0,0,0,1)));const r=u.slice();
 for(let i=1;i<n;i++){u=hmac(pw,u);for(let j=0;j<32;j++)r[j]^=u[j]}return r}
const ROUNDS=30000; /* must match tools/stopbitlib.py */
/* the MQTT password (pwBytes, 1 to 63 bytes) zero-padded to 64 and XORed with both pads; see cmm.pads in the manager */
const mqttEnc=(key,nonce,pw)=>{const p=new Uint8Array(64);p.set(pw);
 const a=hmac(key,utf("mqttpw0\n"+nonce)),b=hmac(key,utf("mqttpw1\n"+nonce));return p.map((x,i)=>x^(i<32?a[i]:b[i-32]))};
if (typeof module !== "undefined") module.exports = {sha, hmac, pbkdf2, hex, unhex, utf, cat, ROUNDS, mqttEnc};
