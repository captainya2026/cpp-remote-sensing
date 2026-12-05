const el=id=>document.getElementById(id);
let images=[];
function options(select,items){
  select.replaceChildren(...items.map(([title,value])=>new Option(title,value)));
  select.disabled=!items.length;
}
function preview(){
  el('pair').replaceChildren();
  const records=[el('early').value,el('late').value].map(id=>images.find(item=>String(item.image_id)===id));
  if(!records.every(Boolean)){el('status').textContent='需要同一样区至少两个不同采集日期的记录。';return;}
  for(const item of records){
    const figure=document.createElement('figure'), img=document.createElement('img'),caption=document.createElement('figcaption');
    img.src='/api/catalog/'+item.image_id+'/preview';
    img.alt=item.name; caption.textContent=item.date+' · '+item.name;
    figure.append(caption,img); el('pair').append(figure);
  }
  el('status').textContent='已按采集日期配对。';
}
function fill(select,items){options(select,items.map(i=>[i.date+' · '+i.name,i.image_id]));}
function updateLate(){
  const early=images.find(i=>String(i.image_id)===el('early').value);
  fill(el('late'),early?images.filter(i=>i.area===early.area && i.date>early.date):[]);
  preview();
}
function updateEarly(){
  const group=images.filter(i=>i.area===el('area').value);
  fill(el('early'),group.filter(i=>i.date<group[group.length-1].date));
  updateLate();
}
el('area').onchange=updateEarly;el('early').onchange=updateLate;el('late').onchange=preview;
(async()=>{
  try{
    const response=await fetch('/api/catalog');
    if(!response.ok) throw Error('影像目录读取失败。');
    images=(await response.json()).filter(i=>i.area && i.date).sort((a,b)=>a.date.localeCompare(b.date));
    options(el('area'),Array.from(new Set(images.map(i=>i.area)),a=>[a,a]));
    updateEarly();
  }catch(error){el('status').textContent=error.message;}
})();
