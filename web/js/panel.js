const panelMode = new URLSearchParams(location.search).get('panel');
if (panelMode && window.parent !== window) {
  document.body.classList.add('embedded');
  document.querySelector('.rail')?.remove();
  document.querySelector('main > h1')?.remove();
  document.querySelectorAll('main a[href]').forEach(a=>{
    if(!a.hasAttribute('download')) a.hidden=true;
  });
  const sections = {
    assets:['history'], buildings:['register-image','history'], jobs:['register-image','library'],
    layers:['register-image','library']
  };
  for(const id of sections[panelMode] || []) {
    const section=document.getElementById(id)?.closest('section');
    if(section) section.hidden=true;
  }
  if(panelMode==='assets' || panelMode==='jobs' || panelMode==='layers') {
    const form=document.querySelector('#task-form');
    if(form) form.hidden=true;
  }
  if(panelMode==='layers'){
    document.querySelector('#history').textContent='可用结果图层';
    document.querySelector('#task-filter').closest('label').hidden=true;
    document.querySelector('#export-tasks').parentElement.hidden=true;
    document.querySelector('#empty-tasks').textContent='暂无已生成的图层。';
  }
  if(panelMode==='buildings'){
    const method=document.querySelector('#task-method');
    if(method) {method.value='buildings';method.dispatchEvent(new Event('change'));method.disabled=true;}
  }
}
