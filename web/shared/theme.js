/* Theme: Auto follows the system; Light and Dark are kept in this browser only. Each click
   first shows the other look, then the system's look kept, then Auto again. */
{const S='<svg aria-hidden="true" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round">',
 T={auto:["Auto (follows the system)",S+'<circle cx="12" cy="12" r="8.5"/><path d="M12 3.5a8.5 8.5 0 0 1 0 17Z" fill="currentColor"/></svg>'],
  light:["Light",S+'<circle cx="12" cy="12" r="4"/><path d="M12 2.5v2M12 19.5v2M2.5 12h2M19.5 12h2M5.3 5.3l1.4 1.4M17.3 17.3l1.4 1.4M5.3 18.7l1.4-1.4M17.3 6.7l1.4-1.4"/></svg>'],
  dark:["Dark",S+'<path d="M20 14.5A8.5 8.5 0 0 1 9.5 4a8.5 8.5 0 1 0 10.5 10.5Z"/></svg>']},
 mq=matchMedia("(prefers-color-scheme: dark)"),b=$("theme"),r=document.documentElement;
 const show=t=>{b.innerHTML=T[t][1];b.title="Theme: "+T[t][0];b.setAttribute("aria-label","Theme: "+T[t][0])};
 show(r.dataset.theme||"auto");
 b.onclick=()=>{const cur=r.dataset.theme||"auto",sys=mq.matches?"dark":"light",nx=cur==="auto"?(sys==="dark"?"light":"dark"):cur===sys?"auto":sys;
  if(nx==="auto")delete r.dataset.theme;else r.dataset.theme=nx;
  try{nx==="auto"?localStorage.removeItem("theme"):localStorage.setItem("theme",nx)}catch(e){}
  show(nx)}}
