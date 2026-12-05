const element = id => document.getElementById(id);
element('change').onsubmit = async event => {
  event.preventDefault();
  const run = event.target.querySelector('button');
  const output = element('difference');
  run.disabled = true;
  output.hidden = true;
  element('summary').textContent = '正在对照…';
  try {
    const files = ['before','after'].map(id=>element(id).files[0]);
    const [a,b] = await Promise.all(files.map(readMask));
    if(a.width!==b.width || a.height!==b.height) throw Error('两期掩膜尺寸不同。');
    const counts=[0,0,0,0];
    const colors=[[242,247,248],[208,93,36],[51,108,174],[78,107,98]];
    for(let i=0;i<a.data.length;i+=4){
      const index=(a.data[i]>0?2:0)+(b.data[i]>0?1:0);
      counts[index]++;
      a.data.set(colors[index],i);
    }
    output.width=a.width;
    output.height=a.height;
    output.getContext('2d').putImageData(a,0,0);
    output.hidden=false;
    element('summary').textContent='橙色 · 疑似新增 '+counts[1]+' 像素；蓝色 · 疑似减少 '+counts[2]+' 像素；灰绿色 · 两期共有 '+counts[3]+' 像素。';
    element('summary').textContent += saveAnalysis('双期建筑掩膜对照', files.map(f=>f.name), element('summary').textContent);
  } catch(error){element('summary').textContent=error.message;}
  finally {run.disabled=false;}
};
