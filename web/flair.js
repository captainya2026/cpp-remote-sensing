const names = ['建筑','透水地表','不透水地表','裸土','水体','针叶林','阔叶林','灌木','葡萄园','草本植被','农业用地','翻耕地'];
const colors = ['b44146','ccad85','73798b','b4754a','3489bd','245942','458759','8e9f53','a35f97','9dc56e','eaba50','976a4c'];
const get = id => document.getElementById(id);
get('infer').onsubmit = async event => {
  event.preventDefault();
  const button = event.target.querySelector('button');
  button.disabled = true;
  get('out').hidden = true;
  get('status').textContent = '正在计算分类图…';
  try {
    const form = new FormData();
    const file = get('file').files[0];
    form.append('image', file);
    const response = await fetch('/api/images/flair', {method:'POST', body:form});
    if (!response.ok) throw Error(response.status === 422 ? '请检查图块尺寸与格式。' : '推理失败，状态码 ' + response.status);
    const bitmap = await createImageBitmap(await response.blob(), {colorSpaceConversion:'none'});
    const ctx = get('map').getContext('2d');
    ctx.canvas.width=bitmap.width; ctx.canvas.height=bitmap.height;
    ctx.drawImage(bitmap,0,0);
    bitmap.close();
    const pixels = ctx.getImageData(0,0,ctx.canvas.width,ctx.canvas.height);
    const counts = names.map(() => 0);
    const palette = colors.map(hex => parseInt(hex,16));
    for(let i=0;i<pixels.data.length;i+=4){
      const id = pixels.data[i];
      counts[id]++;
      const rgb = palette[id];
      pixels.data[i]=rgb>>16; pixels.data[i+1]=(rgb>>8)&255; pixels.data[i+2]=rgb&255;
    }
    ctx.putImageData(pixels,0,0);
    get('legend').replaceChildren();
    counts.forEach((count,id) => {
      if (!count) return;
      const item=document.createElement('li');
      item.style.borderLeft='1rem solid #'+colors[id];
      item.textContent=names[id]+' · '+(100*count/(ctx.canvas.width*ctx.canvas.height)).toFixed(2)+'%';
      get('legend').append(item);
    });
    get('out').hidden=false;
    get('status').textContent='分类完成。' + await saveAnalysis('FLAIR-INC 地表分割', [file.name], names.map((name,i)=>name+' '+counts[i]+' 像素').join('，'));
  } catch(error){get('status').textContent=error.message;}
  finally{button.disabled=false;}
};
