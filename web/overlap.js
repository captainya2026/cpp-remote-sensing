const field=id=>document.getElementById(id);
field('overlap').onsubmit=async event=>{
  event.preventDefault();
  const run=event.target.querySelector('button');
  const canvas=field('intersection');
  const files=['target','zone'].map(id=>field(id).files[0]);
  const size=field('size').valueAsNumber;
  run.disabled=true;
  canvas.hidden=true;
  field('summary').textContent='正在比较…';
  try {
    const {image:target,counts,regions}=await compareMasksOnServer(files,[[240,247,249],[185,223,199],[109,117,122],[190,63,47]]);
    const inside=counts[3],total=counts[2]+inside;
    canvas.width=target.width; canvas.height=target.height;
    canvas.getContext('2d').putImageData(target,0,0);
    canvas.hidden=false;
    const result='重叠图斑 '+regions+' 个。区内目标（红色）'+inside+' 像素，区外目标（灰色）'+(total-inside)+' 像素。'+
      (size>0?'按 '+size+' 米/像素估算，区内面积 '+(inside*size*size).toLocaleString()+' 平方米。':'');
    field('summary').textContent=result+await saveAnalysis('保护区掩膜重叠',files.map(f=>f.name),result);
  } catch(error){field('summary').textContent=error.message;}
  finally{run.disabled=false;}
};
