const pending = document.querySelector('#pending');
const reports = document.querySelector('#reports');
const message = document.querySelector('#message');
pending.checked = new URLSearchParams(location.search).has('pending');
async function renderReports() {
  reports.replaceChildren();
  try {
    for (const key of Object.keys(localStorage).filter(key=>key.startsWith(archivePrefix))) {
      await persistSurvey(JSON.parse(localStorage.getItem(key)));
      localStorage.removeItem(key);
    }
    const response=await fetch('/api/surveys',{cache:'no-store'});
    if (!response.ok) throw Error('读取失败');
    const records=(await response.json()).map(row=>({...JSON.parse(row.record),review:row.review}))
      .sort((a,b)=>b.time.localeCompare(a.time));
    for (const r of records.filter(r=>!pending.checked || !r.review)) {
      const box = document.createElement('details');
      const title = document.createElement('summary');
      title.textContent = new Date(r.time).toLocaleString()+' · '+r.method+' · '+(r.review?'已复核':'待复核');
      const info = document.createElement('pre');
      info.style.cssText='white-space:pre-wrap;overflow-wrap:anywhere';
      info.textContent = r.inputs.join('、')+'\n'+r.summary;
      const label = document.createElement('label');
      label.textContent = '复核意见';
      const note = document.createElement('textarea');
      note.value = r.review;
      label.append(note);
      const save = document.createElement('button');
      save.textContent='保存复核意见';
      save.onclick=async()=>{
        try {
          r.review=note.value.trim();
          const response=await fetch("/api/surveys",{method:"PATCH",body:new URLSearchParams({id:r.id,review:r.review})});
          if(!response.ok) throw Error("更新失败");
          renderReports();
          message.textContent='复核意见已保存。';
        } catch {message.textContent='保存失败，请检查浏览器存储。';}
      };
      const download=document.createElement('button');
      download.className='secondary';
      download.textContent='下载调查简报';
      download.onclick=()=>{
        const body=[title.textContent,info.textContent,'已保存的复核意见：'+(r.review||'待复核')].join('\n\n');
        const a=document.createElement('a');
        a.href=URL.createObjectURL(new Blob(['\uFEFF',body],{type:'text/plain;charset=utf-8'}));
        a.download=r.method+'-'+r.id+'.txt';
        a.click(); setTimeout(()=>URL.revokeObjectURL(a.href),1000);
      };
      box.className='panel';
      box.append(title,info,label,save,download);
      reports.append(box);
    }
    message.textContent=reports.childElementCount+' 份调查';
  } catch {message.textContent='无法同步调查归档，请检查本地后台连接。';}
}
pending.onchange=renderReports;
window.addEventListener('storage',renderReports);
renderReports();
