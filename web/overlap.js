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
    const [target,zone]=await Promise.all(files.map(readMask));
    if(target.width!==zone.width || target.height!==zone.height) throw Error('两幅掩膜尺寸不一致。');
    let inside=0,total=0;
    for(let i=0;i<target.data.length;i+=4){
      const hit=target.data[i]===255, protectedPixel=zone.data[i]===255;
      if(hit) total++;
      if(hit && protectedPixel) inside++;
      target.data.set(hit && protectedPixel?[190,63,47]:hit?[109,117,122]:protectedPixel?[185,223,199]:[240,247,249],i);
    }
    canvas.width=target.width; canvas.height=target.height;
    canvas.getContext('2d').putImageData(target,0,0);
    canvas.hidden=false;
    const result='区内目标（红色）'+inside+' 像素，区外目标（灰色）'+(total-inside)+' 像素。'+
      (size>0?'按 '+size+' 米/像素估算，区内面积 '+(inside*size*size).toLocaleString()+' 平方米。':'');
    field('summary').textContent=result+saveAnalysis('保护区掩膜重叠',files.map(f=>f.name),result);
  } catch(error){field('summary').textContent=error.message;}
  finally{run.disabled=false;}
};
