"use strict";
const $=id=>document.getElementById(id);
const escapeHTML=x=>String(x??"").replace(/[&<>"']/g,k=>({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"}[k]));
const api=async(url,body="",method="POST")=>{
 const r=await fetch(url,{method,body:typeof body==="string"||body instanceof FormData?body:JSON.stringify(body)});
 const text=await r.text();let data;
 try{data=JSON.parse(text)}catch{data={}}
 if(!r.ok)throw Error(data.error||text.slice(0,140)||"请求失败");
 return data;
};
const desk=(op,data)=>api("/desk/"+op,data),native=(op,data)=>api("/api/native/"+op,data);
function error(e){$("alert").hidden=false;$("alert").textContent=e.message;$("alert").scrollIntoView({block:"nearest"})}
function handle(fn){return async event=>{event.preventDefault();$("alert").hidden=true;try{await fn(event)}catch(e){error(e)}}}
function table(columns,rows){return '<div class="scroll"><table><thead><tr>'+columns.map(k=>'<th>'+k+'</th>').join("")+'</tr></thead><tbody>'+rows.map(r=>'<tr>'+r.map(v=>'<td>'+v+'</td>').join("")+'</tr>').join("")+'</tbody></table></div>'}
let pair=false,urls=[],version=0,token=0;
const status={queued:"排队",running:"运行中",completed:"完成",failed:"失败"};
function page(id){
 document.querySelectorAll("main>section").forEach(s=>s.hidden=s.id!==id);
 document.querySelectorAll("nav button").forEach(b=>{if(b.dataset.page===id)b.setAttribute("aria-current","page");else b.removeAttribute("aria-current")});
}
document.querySelectorAll("nav button").forEach(b=>b.onclick=handle(async()=>{
 const id=b.dataset.page;page(id);
 if(id==="jobs")await jobs();
 if(id==="assets")await inventory();
 if(id==="work"&&$("source").value==="library"&&!$("run").disabled)await inputs();
}));
function preview(){
 urls.forEach(URL.revokeObjectURL);urls=[];
 const src=$("source").value;
 let names=[],pictures=[];
 for(let i=0;i<(pair?2:1);i++){
  let path;
  if(src==="demo"){
   const key=pair?["before","after"][i]:$("sample").value;
   path="/desk/preview/"+key;
   names.push({mixed:"Ames 城乡交界　1536 × 1152　2021-08-18",soy:"CDL Soy 农田　512 × 512　2021-08-18",before:"前期 2021-08-18",after:"后期 2023-09-02"}[key]);
  }else if(src==="library"){
   const select=$("pick"+i);if(!select.value)continue;
   path="/api/catalog/"+select.value+"/preview";names.push(select.selectedOptions[0].text);
  }else{
   const f=$("file"+i).files[0];if(!f)continue;
   names.push(f.name);if(/\.tiff?$/i.test(f.name)){names.push("入库后预览");continue}
   path=URL.createObjectURL(f);urls.push(path);
  }
  pictures.push('<img src="'+path+'" alt="'+(pair?(i?"后期":"前期"):"原始影像")+'">');
 }
 $("pictures").innerHTML=pictures.join("")||'<span style="color:white">请选择影像</span>';
 $("caption").textContent=(src==="demo"?"USDA NAIP　/　":"")+names.join("　→　");
}
async function inputs(){
 const v=++version,src=$("source").value;
 $("single").setAttribute("aria-pressed",!pair);$("double").setAttribute("aria-pressed",pair);
 $("choices").hidden=pair;
 $("hint").textContent=pair?"按采集日期选择有共同覆盖的地理影像，后期结果对齐至前期网格。":"可同时提取多种地物。教学影像来自美国艾奥瓦州，耕地模型可能漏检。";
 let form="";
 if(src==="demo")form=pair?"<p>Ames A 同一区域两期航片</p>":'<label>样区<select id="sample"><option value="mixed">Ames 城乡交界</option><option value="soy">CDL Soy 农田</option></select></label>';
 else{
  const options=src==="library"?(await desk("search",{})).map(a=>'<option value="'+a.id+'">'+escapeHTML(a.name+" "+a.date)+'</option>').join(""):"";
  if(v!==version)return;
  for(let i=0;i<(pair?2:1);i++){
   form+='<label>'+(pair?(i?"后期":"前期"):"原图")+(src==="library"?'<select id="pick'+i+'">'+(options||'<option value="">库中暂无影像</option>')+'</select>':'<input type="file" accept=".png,.jpg,.jpeg,.tif,.tiff" id="file'+i+'"></label><label>采集日期<input type="date" id="date'+i+'">')+'</label>';
  }
  if(src==="upload")form+='<p>单幅不超过 10 MiB。双期请用带坐标的 GeoTIFF。</p>';
 }
 $("inputs").innerHTML=form;$("inputs").onchange=preview;preview();
}
$("single").onclick=handle(()=>{pair=false;return inputs()});
$("double").onclick=handle(()=>{pair=true;return inputs()});
$("source").onchange=handle(inputs);
async function imageId(i){
 const src=$("source").value;
 if(src==="demo")return (await desk("sample",pair?["before","after"][i]:$("sample").value)).id;
 if(src==="library")return +$("pick"+i).value;
 const f=$("file"+i).files[0],data=new FormData();
 data.append("image",f);data.append("name",f.name);data.append("date",$("date"+i).value);data.append("area","");
 return (await api("/api/catalog",data)).image_id;
}
function links(id){
 return '<a href="/desk/report/'+id+'" target="_blank" rel="noopener">预览</a>　<a href="/desk/report/'+id+'" download="report-'+id+'.html">下载 HTML</a>';
}
function reportForm(key){
 return '<details><summary>空间统计与精度报告</summary><form data-job="'+key+'"><p>范围留空统计全图。也可按顺序填写凸多边形顶点，坐标从左上角 (0,0) 开始，先列后行。</p><label>像素范围 <input name="roi" placeholder="[[0,0],[50,0],[50,50],[0,50]]"></label><p>可选同网格的单通道 0/255 PNG 真值掩膜。变化检测以新增与减少的并集为前景。请先确认空间配准。</p><input aria-label="参考掩膜" type="file" accept=".png"><button>生成并归档报告</button> <output></output></form></details>';
}
$("results").onsubmit=handle(async event=>{
 const form=event.target, data=new FormData(form),file=form.querySelector("input[type=file]").files[0];
 if(file)data.append("truth",file);
 const output=form.querySelector("output");
 output.textContent="";
 const r=await api("/desk/report/"+form.dataset.job,data);
 output.innerHTML=links(r.id);
});
function render(rows){
 $("results").innerHTML=rows.map(r=>{
  const state=status[r.status]||r.status;
  const info=r.info||{};
  const src="/desk/result/"+r.key;
  const layer=r.type==="变化监测"?"":'<label>叠加原图 <input type="range" min="0" max="100" value="0" aria-label="原图透明度"></label>';
  const headline=info["候选道路像素"]??info["候选耕地像素"]??info["建筑像素"];
  const stats=Object.entries(info).filter(([k,v])=>v!==""&&v!==null).map(([k,v])=>'<p>'+escapeHTML(k)+'　'+escapeHTML(v)+'</p>').join("");
  const explanation=r.type==="变化监测"?"橙色新增，蓝色减少，绿色共有。变化只统计共同有效区。":r.type==="道路提取"?"树冠、阴影可能造成路面断裂。":r.type==="建筑物提取"?"相连屋顶可能合并，斑块数不等于楼栋数。":"候选范围需对照调查记录，空结果不能证明没有耕地。";
  return '<article class="panel"><h2>'+escapeHTML(r.type+"　"+r.key+"　"+state)+'</h2>'+(state==="完成"?'<div class="result"><div class="stack"><img src="'+src+'" alt="结果图层"><img class="overlay" src="/api/catalog/'+Number(r.image)+'/preview" alt=""></div><div>'+layer+(headline!=null?'<b>'+Number(headline).toLocaleString()+' 像素</b>':'')+stats+'<p>'+explanation+'</p><a download="'+r.key+'.png" href="'+src+'">下载结果图层</a></div></div>'+reportForm(r.key):state==="失败"?stats:"")+'</article>';
 }).join("");
 $("results").querySelectorAll("input[type=range]").forEach(slider=>slider.oninput=()=>{
  slider.closest(".result").querySelector(".overlay").style.opacity=slider.value/100;
 });
}
$("run").onclick=handle(async()=>{
 const kinds=pair?["变化监测"]:Array.from(document.querySelectorAll("#choices input:checked"),n=>n.value);
 if(!kinds.length)throw Error("请勾选提取对象");
 const source=$("source").value;
 for(let i=0;i<(pair?2:1);i++){
  if(source==="library"&&!$("pick"+i).value)throw Error("请先选择影像");
  if(source==="upload"&&(!$("file"+i).files[0]||$("file"+i).files[0].size>10485760))throw Error("请选择 10 MiB 以内的影像");
 }
 if(pair&&source==="upload"&&(!$("date0").value||$("date0").value>=$("date1").value))throw Error("请填写有效的前后期日期");
 const controls=document.querySelectorAll("#work button,#work input,#work select");
 const n=++token;controls.forEach(c=>c.disabled=true);$("progress").textContent="准备影像…";$("results").innerHTML="";
 try{
  const ids=[await imageId(0)];if(pair)ids.push(await imageId(1));
  if(source==="upload")$("pictures").innerHTML=ids.map(id=>'<img alt="上传影像" src="/api/catalog/'+id+'/preview">').join("");
  const keys=[];
  if(kinds.length===3){
   const project=await native("submit",{name:"联合分析 "+ids[0],image:ids[0]});
   const jobs=project.jobs;
   for(const k of kinds)keys.push((k==="建筑物提取"?"B":"S")+jobs[k]);
  }else for(const k of kinds){
   if(k==="建筑物提取")keys.push("B"+(await native("submit",{image:ids[0]})).id);
   else keys.push("S"+(await native("enqueue",{kind:k,args:ids})).id);
  }
  for(let tick=0;tick<240&&n===token;tick++){
   const history=await desk("history"),rows=keys.map(k=>history.find(r=>r.key===k)).filter(Boolean);
   const done=rows.filter(r=>["完成","失败","completed","failed"].includes(r.status)).length;
   $("progress").textContent="已结束 "+done+" / "+keys.length+"　结果见下方";
   render(rows);if(done===keys.length)return;
   await new Promise(resolve=>setTimeout(resolve,1000));
  }
  $("progress").textContent="可在任务记录中继续查看";
 }catch(e){$("progress").textContent="";throw e}
 finally{controls.forEach(c=>c.disabled=false)}
});
async function study(text,op="farm"){
 $("study").textContent="正在计算…";
 try{
  const data=await desk(op,text),m=data.metrics;
  const number=v=>v==null?"—":v.toFixed(1);
  $("study").innerHTML=(data.dates?"<p>观测日期　"+data.dates.map(escapeHTML).join(" → ")+"</p>":"")+'<p>共 '+data.count+' 块地，待测 '+data.rows.length+' 块。'+(m.count?'平均绝对误差 '+number(m.mae)+' kg/ha，均方根误差 '+number(m.rmse)+' kg/ha。':'')+(data.accuracy!=null?'分类准确率 '+(100*data.accuracy).toFixed(1)+'%，仅限本次两类小麦留出集。':'')+'</p>'+table(["地块",data.dates?data.dates.length+" 期 NDVI":"八周 NDVI","最近质心","KNN","决策树","调查类别","估算单产","实测单产"],data.rows.map(r=>[escapeHTML(r.id),r.chart,...[r.label,r.knn,r.tree,r.actual].map(escapeHTML),number(r.yield),number(r.observed)]));
 }catch(e){$("study").textContent="";throw e}
}
$("example").onclick=handle(()=>study(""));
$("csv").onchange=handle(async()=>{const f=$("csv").files[0];if(!f?.size)throw Error("请选择非空地块表");await study(await f.text())});
async function labels(){
 const rows=await (await fetch("/desk/labels")).json();
 $("label-list").innerHTML=rows.length?table(["编号","任务","影像","来源","版本","操作"],rows.map(r=>[r.id,escapeHTML(r.kind),escapeHTML(r.ids.join(" → ")),escapeHTML(r.source),escapeHTML(r.version),'<button data-label="'+r.id+'">删除样本</button>'])):"暂无标注样本";
 $("label-list").querySelectorAll("button").forEach(b=>b.onclick=handle(async()=>{
  if(confirm("删除样本和参考标签，保留原始影像？")){await api("/desk/labels/"+b.dataset.label,"","DELETE");await labels()}
 }));
}
$("kind").onchange=()=>{$("second").hidden=$("kind").value!=="变化监测"};
$("label-form").onsubmit=handle(async()=>{
 const data=new FormData($("label-form")),ids=[+$("first").value];
 if($("kind").value==="变化监测")ids.push(+$("second").value);
 if(ids.includes(0))throw Error("请先在影像解译中导入影像");
 data.set("meta",JSON.stringify({ids,source:$("origin").value,version:$("revision").value}));
 await api("/desk/labels",data);await labels();
});
async function inventory(){
 const box=$("bbox").value.trim(),rows=await desk("search",box?{bbox:box.split(/[,， ]+/).map(Number)}:{});
 $("first").innerHTML=$("second").innerHTML=rows.map(r=>'<option value="'+r.id+'">'+r.id+' '+escapeHTML(r.name)+'</option>').join("");
 await labels();
 const c=await desk("check");
 $("health").textContent="共 "+c.images+" 幅影像，已建立空间索引 "+c.indexed+" 幅。本次匹配 "+rows.length+" 幅。数据库检查 "+c.check+"，外键异常 "+c.foreign+" 条。";
 $("inventory").innerHTML=table(["预览","名称","采集日期","尺寸","波段","空间范围","操作"],rows.map(r=>['<img alt="影像" src="/api/catalog/'+r.id+'/preview">',escapeHTML(r.name),escapeHTML(r.date),r.width+" × "+r.height,r.bands,escapeHTML(r.extent?JSON.parse(r.extent).map(x=>x.toFixed(4)).join(", "):r.note),'<button data-remove="'+r.id+'">删除</button>']));
 $("inventory").querySelectorAll("button").forEach(b=>b.onclick=handle(async()=>{if(confirm("删除此影像及关联成果？")){await api("/api/catalog/"+b.dataset.remove,"","DELETE");await inventory()}}));
}
$("backup").onclick=handle(async()=>{$("saved").textContent="已备份至 "+(await desk("backup")).file});
$("find").onsubmit=handle(inventory);$("reset").onclick=handle(()=>{$("bbox").value="";return inventory()});
async function jobs(){
 const rows=await desk("history");
 $("records").innerHTML=table(["编号","类型","影像编号","状态","操作"],rows.map(r=>{
 const s=status[r.status]||r.status;
 return [escapeHTML(r.code||r.key),escapeHTML(r.type),escapeHTML(r.ids.join(" → ")),escapeHTML(s), (s==="完成"?'<button data-show="'+r.key+'">查看</button>':"")+(["完成","失败"].includes(s)?'<button data-drop="'+r.key+'">删除</button>':"")]}));
 $("records").querySelectorAll("button").forEach(b=>b.onclick=handle(async()=>{
  if(b.dataset.show){page("work");render(rows.filter(r=>r.key===b.dataset.show));$("results").scrollIntoView();return}
  const key=b.dataset.drop,id=+key.slice(1);
  if(confirm("只删除任务及其结果，保留影像？")){
   if(key[0]==="B")await api("/api/tasks/"+id,"","DELETE");else await native("delete",{id});
   await jobs();
  }
 }));
 const reports=await (await fetch("/desk/reports")).json();
 $("reports").innerHTML=reports.length?table(["报告","任务","生成时间 UTC","操作"],reports.map(([id,key,date])=>[id,escapeHTML(key),escapeHTML(date),links(id)+'　<button data-report="'+id+'">删除报告</button>'])):"暂无报告";
 $("reports").querySelectorAll("button").forEach(b=>b.onclick=handle(async()=>{
  if(confirm("删除本份报告？")){await api("/desk/report/"+b.dataset.report,"","DELETE");await jobs()}
 }));
 $("events").innerHTML=table(["内部编号","状态","UTC"],(await desk("check")).events.map(r=>r.map(escapeHTML)));
}
$("refresh").onclick=handle(jobs);page("work");inputs().catch(error);
fetch("/api/health").then(r=>$("service").textContent=r.ok?"本机服务在线":"连接异常").catch(error);

$("season").onsubmit=handle(async event=>{
 const files=Array.from($("series").files);
 if(files.length<3||files.length>512||files.some(f=>f.size>10485760))throw Error("需要 3 到 512 幅影像，每幅不超过 10 MiB");
 const geo=await $("geo").files[0].text(),labels=await $("survey").files[0].text();
 const observations=[],button=event.target.querySelector("button");
 button.disabled=true;
 try{
  for(const f of files){
   $("study").textContent="正在处理 "+f.name;
   const form=new FormData();
   form.append("image",f);form.append("geo",geo);
   form.append("red",$("red").value);form.append("nir",$("nir").value);
   observations.push({name:f.name,values:await desk("observe",form)});
  }
  await study({observations,labels},"season");
 }catch(e){$("study").textContent="";throw e}
 finally{button.disabled=false}
});
