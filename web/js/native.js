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
 if(id==="tools")await loadTools();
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
function bindPolygon(form){
 const stack=form.closest("article").querySelector(".stack");
 const image=stack.querySelector("img"),input=form.elements.roi;
 const svg=document.createElementNS("http://www.w3.org/2000/svg","svg");
 svg.style.cssText="position:absolute;pointer-events:none";
 stack.append(svg);
 let points=[];
 function paint(){
  const w=image.naturalWidth,h=image.naturalHeight;
  if(!w||!h)return;
  svg.setAttribute("viewBox","0 0 "+w+" "+h);
  Object.assign(svg.style,{left:image.offsetLeft+"px",top:image.offsetTop+"px",width:image.offsetWidth+"px",height:image.offsetHeight+"px"});
  const radius=4*Math.max(w/image.offsetWidth,h/image.offsetHeight);
  svg.innerHTML='<polygon points="'+points.join(" ")+'" fill="#26c9cf44" stroke="#ffca55" stroke-width="'+radius/2+'"/>'+
   points.map(([x,y])=>'<circle cx="'+x+'" cy="'+y+'" r="'+radius+'" fill="#ffca55"/>').join("");
 }
 function update(){
  input.value=points.length?JSON.stringify(points):"";
  paint();
 }
 input.oninput=()=>{
  try{
   const a=JSON.parse(input.value);
   points=Array.isArray(a)&&a.every(p=>Array.isArray(p)&&p.length===2&&p.every(Number.isFinite))?a:[];
  }catch{points=[]}
  paint();
 };
 form.querySelector("[data-undo]").onclick=()=>{points.pop();update()};
 form.querySelector("[data-reset]").onclick=()=>{points=[];update()};
 image.style.cursor="crosshair";
 image.onload=paint;
 image.onclick=e=>{
  const box=image.getBoundingClientRect(),w=image.naturalWidth,h=image.naturalHeight;
  const scale=Math.min(box.width/w,box.height/h);
  const x=Math.floor((e.clientX-box.left-box.width/2)/scale+w/2);
  const y=Math.floor((e.clientY-box.top-box.height/2)/scale+h/2);
  if(x>=0&&x<w&&y>=0&&y<h){
   form.closest("details").open=true;
   points.push([x,y]);update();
  }
 };
 const observer=new ResizeObserver(()=>{if(!image.isConnected)observer.disconnect();else paint()});
 observer.observe(image);
}
function reportForm(key){
 return '<details><summary>空间统计与精度报告</summary><form data-job="'+key+'"><p>单击上图添加不自交的多边形顶点，留空统计全图。也可按顺序填写不自交的多边形顶点，坐标从左上角 (0,0) 开始，先列后行。</p><button type="button" data-undo>撤销顶点</button> <button type="button" data-reset>清空范围</button> <label>像素范围 <input name="roi" placeholder="[[0,0],[50,0],[50,50],[0,50]]"></label><p>可选同网格的单通道 0/255 PNG 真值掩膜。变化检测以新增与减少的并集为前景。请先确认空间配准。</p><input aria-label="参考掩膜" type="file" accept=".png"><button>生成并归档报告</button> <output></output></form></details>';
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
 $("results").querySelectorAll("form[data-job]").forEach(bindPolygon);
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
 $("label-list").innerHTML=rows.length?table(["编号","任务","影像","地块与调查","来源","版本","操作"],rows.map(r=>[r.id,escapeHTML(r.kind),escapeHTML(r.ids.map((id,i)=>id+(r.dates?.[i]?" ("+r.dates[i]+")":"")).join(" → ")),escapeHTML(r.plot?[r.plot,r.year,r.season,r.crop,r.kind==="作物估产"&&r.label!=null?r.label+" kg/ha":""].filter(v=>v!=="").join(" · "):"—"),escapeHTML(r.source),escapeHTML(r.version),(r.plot?panel==="samples"?"":'<button data-predict="'+r.id+'">预测</button> ':'<a target="_blank" rel="noopener" href="/desk/labels/'+r.id+'/mask">查看掩膜</a> ')+'<button data-label="'+r.id+'">删除样本</button>'])):"暂无标注样本";
 $("label-list").querySelectorAll("button").forEach(b=>b.onclick=handle(async()=>{
  if(b.dataset.predict){
   const row=rows.find(r=>r.id===+b.dataset.predict);
   const result=await native("enqueue",{kind:row.kind,args:[row.id]});
   b.textContent="已提交 S"+result.id;b.disabled=true;return;
  }
  if(confirm("删除样本和参考标签，保留原始影像？")){await api("/desk/labels/"+b.dataset.label,"","DELETE");await labels()}
 }));
}
$("kind").onchange=()=>{
 const farm=$("kind").value.startsWith("作物"),mask=$("label-form").elements.mask;
 $("second").hidden=$("kind").value!=="变化监测";
 $("first").hidden=mask.hidden=mask.disabled=farm;
 $("farmLabel").hidden=$("farmLabel").disabled=!farm;
 $("yieldFields").hidden=$("kind").value!=="作物估产";
};
$("kind").onchange();
$("label-form").onsubmit=handle(async()=>{
 const data=new FormData($("label-form")),kind=$("kind").value;
 const meta={ids:[+$("first").value],source:$("origin").value,version:$("revision").value};
 if(kind==="变化监测")meta.ids.push(+$("second").value);
 if(kind.startsWith("作物")){
  Object.assign(meta,{ids:[...$("seasonImages").selectedOptions].map(o=>+o.value),plot:+$("fieldId").value,useLibrary:true,
   bands:[+$("sampleRed").value,+$("sampleNir").value],year:+$("surveyYear").value,season:$("seasonName").value.trim(),
   crop:$("surveyCrop").value.trim(),raw:$("surveyYield").value===""?null:+$("surveyYield").value,unit:$("yieldUnit").value});
  if(!meta.plot||meta.ids.length<3)throw Error("请登记地块并选择至少三个日期的影像");
 }
 if(meta.ids.includes(0))throw Error("请先在影像库登记影像");
 if(kind==="变化监测"&&meta.ids[0]===meta.ids[1])throw Error("请选择不同的前后期影像");
 const ref=$("sampleReference")?.value;
 if(!kind.startsWith("作物")&&ref){
  const response=await fetch("/tools/material/"+ref);
  if(!response.ok)throw Error("参考掩膜已不可用，请刷新后重新选择");
  data.set("mask",await response.blob(),"reference.png");
 }
 data.set("meta",JSON.stringify(meta));
 await api("/desk/labels",data);
 if(panel==="samples"&&view==="add"){
  $("label-form").elements.mask.value="";
  saved($("label-form"),"样本已登记");
 }else await labels();
});
async function inventory(){
 const box=$("bbox").value.trim(),rows=await desk("search",box?{bbox:box.split(/[,， ]+/).map(Number)}:{});
 if(panel!=="spatial"){
  $("first").innerHTML=$("second").innerHTML=rows.map(r=>'<option value="'+r.id+'">'+r.id+' '+escapeHTML(r.name)+'</option>').join("");
 $("seasonImages").innerHTML=optionsFor(rows.map(r=>[r.id,r.date+" · "+r.name]));
 $("fieldId").innerHTML=optionsFor((await toolsApi("materials")).filter(r=>r[2]==="地块"));
 await labels();
 }
 // 讲解：影像总数、空间索引数和本次匹配数含义不同，数据库完整性与外键异常可通过 /desk/check 核对。
 $("inventory").innerHTML=table(["预览","名称","采集日期","尺寸","波段","空间范围","操作"],rows.map(r=>['<img alt="影像" src="/api/catalog/'+r.id+'/preview">',escapeHTML(r.name),escapeHTML(r.date),r.width+" × "+r.height,r.bands,escapeHTML(r.extent?JSON.parse(r.extent).map(x=>x.toFixed(4)).join(", "):r.note),'<button data-remove="'+r.id+'">删除</button>']));
 if(panel==="spatial"){
  $("inventory").querySelectorAll("tr").forEach(tr=>tr.lastElementChild.remove());
  return;
 }
 $("inventory").querySelectorAll("button").forEach(b=>b.onclick=handle(async()=>{if(confirm("删除此影像及关联成果？")){await api("/api/catalog/"+b.dataset.remove,"","DELETE");await inventory()}}));
}
$("backup").onclick=handle(async()=>{$("saved").textContent="已备份至 "+(await desk("backup")).file});
$("find").onsubmit=handle(inventory);$("reset").onclick=handle(()=>{$("bbox").value="";return inventory()});
async function jobs(){
 $("jobDetail").replaceChildren();
 $("archiveRows").innerHTML=(await toolsApi("archives")).map(([date,id,title,body])=>'<details><summary>'+escapeHTML(date+" · #"+id+" · "+title)+'</summary><pre style="white-space:pre-wrap">'+escapeHTML(body)+'</pre></details>').join("")||"暂无归档";
 const rows=await desk("history");
 $("records").innerHTML=table(["编号","类型","输入编号","状态","操作"],rows.map(r=>{
 const s=status[r.status]||r.status;
 return [escapeHTML(r.code||r.key),escapeHTML(r.type),escapeHTML((r.type.startsWith("作物")?"样本 ":"")+r.ids.join(" → ")),escapeHTML(s), (["完成","失败"].includes(s)?'<button data-show="'+r.key+'">查看</button>':"")+(["完成","失败"].includes(s)?'<button data-drop="'+r.key+'">删除</button>':"")]}));
 $("records").querySelectorAll("button").forEach(b=>b.onclick=handle(async()=>{
  if(b.dataset.show){
   const job=rows.find(r=>r.key===b.dataset.show);
   if(job.type.startsWith("作物")||["失败","failed"].includes(job.status)){
    $("jobDetail").innerHTML=table(["字段","结果"],Object.entries(job.info||{}).map(([k,v])=>[escapeHTML(k),escapeHTML(typeof v==="object"?JSON.stringify(v):v)]));
    return;
   }
   page("work");render(rows.filter(r=>r.key===b.dataset.show));$("results").scrollIntoView();return}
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
$("refresh").onclick=handle(jobs);page("work");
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

// GIS panels share the same C++ endpoints in the desktop and embedded views.
const toolsApi=(op,data)=>api("/tools/"+op,data);
const optionsFor=rows=>rows.map(([id,name])=>'<option value="'+escapeHTML(id)+'">'+escapeHTML(name)+'</option>').join("");
let geoUrl,geoVersion=0;
function clearGeo(){
 ++geoVersion;
 if(geoUrl)URL.revokeObjectURL(geoUrl);
 if(rawPreview)URL.revokeObjectURL(rawPreview);
 $("geoOutput").replaceChildren();
}
let rawPreview;
$("qualityPanel").onsubmit=handle(async e=>{
 clearGeo();
 const seq=geoVersion,data=new FormData(e.target);
 const r=await fetch("/tools/quality",{method:"POST",body:data});
 if(!r.ok)throw Error((await r.json()).error);
 const result=await r.blob();
 if(seq!==geoVersion)return;
 geoUrl=URL.createObjectURL(result);
 rawPreview=URL.createObjectURL(data.get("prediction"));
 const scores=JSON.parse(r.headers.get("X-Quality"));
 $("geoOutput").innerHTML='<div class="row"><img width="45%" alt="原始掩膜" src="'+rawPreview+'"><img width="45%" alt="修整结果" src="'+geoUrl+'"></div><p>左侧原始，右侧修整。<a download="clean.png" href="'+geoUrl+'">下载修整结果</a></p>'+
 (scores?table(["阶段","IoU","F1","Kappa","精确率","召回率","TP","FP","FN","TN"],scores.map((row,i)=>[i?"修整后":"修整前",...row.map((v,j)=>j<5?v?.toFixed(4)??"—":v)])):"提供同尺寸参考掩膜后可比较精度。");
});
async function scenePage(image,offset=0){
 const seq=geoVersion;
 $("geoOutput").textContent="正在计算 64 × 64 窗口…";
 const data=await toolsApi("scenes",{image,offset});
 if(seq!==geoVersion)return;
 const end=offset+data.rows.length;
 $("geoOutput").innerHTML='<p>完整窗口 '+(offset+1)+'–'+end+' / '+data.total+'，跳过边缘不足 64 像素的部分。适用于接近 EuroSAT 的 8 位 RGB 影像。</p>'+
 table(["起始列","起始行","预测类别","模型概率"],data.rows.map(([x,y,k,p])=>[x,y,escapeHTML(k),p==null?"—":(100*p).toFixed(1)+"%"]))+
 (offset?'<button data-offset="'+(offset-16)+'">上一页</button>':"")+(end<data.total?'<button data-offset="'+end+'">下一页</button>':"");
 $("geoOutput").querySelectorAll("button").forEach(b=>b.onclick=handle(()=>scenePage(image,+b.dataset.offset)));
}
let network,originPoint,targetPoint,blocks=[];
function showPoints(){
 $("points").textContent="起点 "+(originPoint||"自动")+" · 终点 "+(targetPoint||"自动")+" · 阻断 "+(blocks.join(" / ")||"无");
}
function resetNetwork(){
 network=null;originPoint=targetPoint=null;blocks=[];showPoints();
}
$("resetRoad").onclick=()=>{resetNetwork();clearGeo()};
$("undoBlock").onclick=()=>{blocks.pop();showPoints()};
$("roadSource").onchange=()=>{resetNetwork();clearGeo()};
function pixel(e){
 const img=e.target,r=img.getBoundingClientRect();
 return [Math.floor((e.clientX-r.left)*img.naturalWidth/r.width),Math.floor((e.clientY-r.top)*img.naturalHeight/r.height)];
}
async function runRoad(image,seq){
 const button=$("geoForm").querySelector('button[type=submit]');
 button.disabled=true;
 try{
  if(!network){
   const r=await fetch("/tools/roads",{method:"POST",body:JSON.stringify({image,material:+$("roadSource").value})});
   if(!r.ok)throw Error((await r.json()).error);
   const mask=await r.blob();
   if(seq!==geoVersion)return;
   network=mask;
  }
  const params=new URLSearchParams({color:1,radius:$("radius").value,blocks:blocks.flat().join(" ")});
  if(originPoint&&targetPoint)for(const [k,v] of Object.entries({sx:originPoint[0],sy:originPoint[1],ex:targetPoint[0],ey:targetPoint[1]}))params.set(k,v);
  const r=await fetch("/api/lab/road?"+params,{method:"POST",body:network});
  if(!r.ok)throw Error(await r.text());
  const [parts,total,largest,start,end,base,cost,a,d]=r.headers.get("X-Network").split(",").map(Number);
  const blob=await r.blob();
  if(seq!==geoVersion)return;
  geoUrl=URL.createObjectURL(blob);
  const dist=v=>v<0?"不可达":v.toFixed(2);
  $("geoOutput").innerHTML='<p>绿色为当前路线，黄色为原路线，红色为阻断区。修改选点后请重新运行。</p><img id="roadView" style="width:min(100%,760px);cursor:crosshair" alt="模拟路网"><p><a download="route.png" href="'+geoUrl+'">下载路径图</a></p>'+
   table(["连通区","最大分区 / 道路格","原距离","阻断后","绕行增量","A* / Dijkstra 访问格数"],[[parts,largest+" / "+total,dist(base),dist(cost),cost<0?"—":dist(cost-base),a+" / "+d]]);
  const img=$("roadView");
  img.onload=()=>{
   const point=i=>[i%img.naturalWidth,Math.floor(i/img.naturalWidth)];
   originPoint=point(start);targetPoint=point(end);showPoints();
  };
  img.onclick=e=>{
   const point=pixel(e),pick=$("pickMode").value;
   if(pick==="start")originPoint=point;
   else if(pick==="end")targetPoint=point;
   else if(blocks.length<100)blocks.push(point);
   showPoints();
  };
  img.src=geoUrl;
 }finally{button.disabled=false}
}
function marker(){
 const img=$("reviewImage");
 for(const [axis,size,prop] of [["X",img.naturalWidth,"left"],["Y",img.naturalHeight,"top"]]){
  const field=$("review"+axis);
  field.max=size-1;
  $("marker").style[prop]=(100*(+field.value+0.5)/size)+"%";
 }
}
$("reviewImage").onload=marker;
$("reviewX").oninput=$("reviewY").oninput=marker;
$("reviewImage").onclick=e=>{[$("reviewX").value,$("reviewY").value]=pixel(e);marker()};
async function reviews(extra={}){
 const image=+$("gridImage").value;
 if(!image)return;
 const rows=await toolsApi("reviews",{image,...extra});
 if(image!==+$("gridImage").value||$("operation").value!=="review")return;
 if(extra.note)$("noteText").value="";
 $("geoOutput").innerHTML=table(["编号","位置","复核意见","操作"],rows.map(([id,x,y,n])=>[id,'<button data-point="'+x+','+y+'">'+x+', '+y+'</button>',escapeHTML(n),'<button data-remove="'+id+'">删除</button>']));
 $("geoOutput").querySelectorAll("button").forEach(b=>b.onclick=handle(async()=>{
  if(b.dataset.point){[$("reviewX").value,$("reviewY").value]=b.dataset.point.split(",");marker()}
  else if(confirm("删除这条复核意见？"))await reviews({remove:+b.dataset.remove});
 }));
}
async function loadTools(){
 const review=$("operation").value==="review",roads=$("operation").value==="roads";
 $("roadInputs").hidden=!roads;$("reviewInputs").hidden=!review;
 $("geoForm").querySelector("button[type=submit]").textContent=review?"保存意见":roads?"比较路径":"运行分析";

 clearGeo();
 const mode=$("operation").value, pairMode=mode==="pair", fence=mode==="fence";
 $("materialsPanel").hidden=mode!=="materials";
 $("downloadsPanel").hidden=mode!=="downloads";
 $("qualityPanel").hidden=mode!=="quality";
 $("geoForm").hidden=["materials","downloads","quality"].includes(mode);
 if(mode==="quality")return;
 if(mode==="downloads")return loadDownloads();
 if(mode==="materials"){
  if(dataView&&view==="add")return;
  if(!dataView||view==="draw"){
  const images=await desk("search",{});
  $("drawImage").innerHTML=optionsFor(images.map(i=>[i.id,i.name]));
  $("drawImage").onchange();
  if(dataView)return;
  }
  const list=await toolsApi("materials");
  if(!list.length){$("materialsList").textContent="暂无参考资料";return}
  $("materialsList").innerHTML=table(["资料","类型","字节","查看"],list.map(([id,name,kind,size])=>
   ['<a download="'+escapeHTML(name)+'" href="/tools/material/'+id+'">'+escapeHTML(name)+'</a>',escapeHTML(kind),size,
    kind==="参考掩膜"?'<img alt="掩膜" width="92" src="/tools/material/'+id+'">':'<button data-geometry="'+id+'">查看范围</button>']));
  return;
 }
 $("secondImage").hidden=!pairMode;
 $("spectralFields").hidden=mode!=="ecology";
 $("boundsLabel").hidden=$("archiveLabel").hidden=pairMode||roads||review||mode==="scenes";
 $("buildingLabel").hidden=!fence;
 const images=await desk("search",{}),grid=$("gridImage"),old=grid.value;
 grid.innerHTML=optionsFor(images.map(i=>[i.id,i.name+" · "+i.date+" · "+i.bands+" 波段"]));
 if(images.some(i=>String(i.id)===old))grid.value=old;
 const history=fence?await desk("history"):[];
 if(roads)$("roadSource").innerHTML=optionsFor([[0,"模型提取"],...(await toolsApi("materials")).filter(r=>r[2]==="道路")]);
 grid.onchange=()=>{
  clearGeo();resetNetwork();
  if(review&&grid.value){
   $("reviewImage").src="/api/catalog/"+grid.value+"/preview";
   $("reviewX").value=$("reviewY").value=0;$("noteText").value="";
   reviews().catch(error);
  }
  $("otherImage").innerHTML=optionsFor(images.filter(i=>i.id!==+grid.value).map(i=>[i.id,i.name+" · "+i.date]));
  $("buildingJob").innerHTML=optionsFor(history.filter(r=>r.image===+grid.value&&r.key.startsWith("B")&&r.status==="completed").map(r=>[r.key.slice(1),r.key]))||'<option value="">无已完成的建筑任务</option>';
 };
 grid.onchange();
 if(!pairMode&&!review&&!roads){
  const rows=(await toolsApi("materials")).filter(r=>r[2]===(fence?"保护区":"地块"));
  $("boundary").innerHTML=optionsFor(fence?rows:[[0,"整幅影像"],...rows]);
 }
}
$("operation").onchange=handle(loadTools);
$("indexName").onchange=()=>{$("breaks").value=$("indexName").selectedIndex?"0,0.25,0.5":"0,25,75"};
$("geoForm").onchange=e=>{if(!["roads","review"].includes($("operation").value))clearGeo()};
$("geoForm").onsubmit=handle(async()=>{
 clearGeo();
 if($("operation").value==="review")return reviews({note:$("noteText").value.trim(),x:+$("reviewX").value,y:+$("reviewY").value});
 const seq=geoVersion,align=$("operation").value==="pair",image=+$("gridImage").value;
 if($("operation").value==="scenes")return scenePage(image);
 if($("operation").value==="roads")return runRoad(image,seq);
 const nums=(id,n)=>{
  const values=$(id).value.trim().split(/[,，\s]+/);
  if(values.length!==n||values.some(x=>!x||!Number.isFinite(+x)))throw Error("请填写 "+n+" 个数字");
  return values.map(Number);
 };
 const args=align?{grid:image,source:+$("otherImage").value}:{image,mode:$("operation").value==="fence"?"保护区":"光谱",
  material:+$("boundary").value,task:+$("buildingJob").value,archive:$("saveAnalysis").checked};
 if(args.mode==="光谱")Object.assign(args,{index:$("indexName").selectedIndex,bands:nums("channels",4),cuts:nums("breaks",3)});
 if(align&&!args.source)throw Error("请先登记第二期影像");
 const button=$("geoForm").querySelector("button[type=submit]");
 button.disabled=true;
 try{
  const r=await fetch(align?"/api/native/pair":"/tools/analyze",{method:"POST",body:JSON.stringify(args)});
  if(!r.ok)throw Error((await r.json()).error);
  const blob=await r.blob();
  if(seq!==geoVersion)return;
  geoUrl=URL.createObjectURL(blob);
  const out=$("geoOutput"),s=JSON.parse(r.headers.get("X-Analysis"));
  out.innerHTML='<a href="'+geoUrl+'" download="'+(align?'aligned.tif':'analysis.png')+'">下载'+(align?'对齐后的 GeoTIFF':'分析图')+'</a>';
  if(align)return;
  out.innerHTML+='<p><img style="width:min(100%,580px)" alt="专题图" src="'+geoUrl+'"></p>';
  out.innerHTML+=s.counts?'<p>浅褐至深绿依次为一至四级，灰色不参与统计。有效像元 '+s.valid+'</p>'+table(["等级","像元","占比"],s.counts.map((n,i)=>[i+1,n,(100*n/s.valid).toFixed(2)+"%"]))+
   table(["线程数","耗时 (ms)"],s.ms.map((t,i)=>[2**i,t.toFixed(2)])):
   table(["相交像元","连通图斑","平方米"],[[s.pixels,s.count,s.sqm??"无空间尺度"]]);
 }finally{button.disabled=false}
});
$("materialForm").onsubmit=handle(async e=>{
 await toolsApi("add",new FormData(e.target));e.target.reset();
 if(dataView){
  e.target.elements.namedItem("kind").onchange();
  saved(e.target,"资料已登记");
 }else await loadTools();
});
$("materialsList").onclick=e=>{if(e.target.dataset.geometry)handle(async e=>{
 const id=e.target.dataset.geometry;

 const data=await api("/tools/material/"+id,null,"GET");
 e.target.closest("td").textContent=(data.features?.length??1)+" 个几何对象";
})(e)};
async function loadDownloads(){
 const d=await toolsApi("downloads");
 for(const [id,field] of [["region",d.areas],["sceneDate",d.products]]){
  const el=$(id),old=el.value;el.innerHTML=optionsFor(Object.keys(field).map(k=>[k,k]));
  if(old in field)el.value=old;
 }
 $("downloadForm").hidden=d.offline;
 $("downloadForm").onchange=()=>{$("sceneInfo").textContent=d.offline?"离线版仅可查看记录":"西南东北边界 "+d.areas[$("region").value]+" · "+d.products[$("sceneDate").value]};
 $("downloadForm").onchange();
 $("downloadList").innerHTML=table(["编号","样区与日期","状态","详情","操作"],d.jobs.map(([id,p,status,detail])=>
  ["S"+id,escapeHTML(JSON.parse(p).join(" · ")),escapeHTML(status),escapeHTML(detail),["完成","失败"].includes(status)?'<button data-remove="'+id+'">移除记录</button>':""]));
}
$("downloadForm").onsubmit=handle(async()=>{
 await native("enqueue",{kind:"下载",args:[$("region").value,$("sceneDate").value]});await loadDownloads();
});
$("updateDownloads").onclick=handle(loadDownloads);
$("downloadList").onclick=handle(async e=>{
 const id=+e.target.dataset.remove;
 if(id&&confirm("只移除下载记录，保留影像？")){await native("delete",{id});await loadDownloads()}
});
$("validateFarm").onclick=handle(async()=>{
 const data=await toolsApi("validate");
 const rows=[...data.folds,{...data,fold:"汇总"}];
 $("validation").innerHTML='<img alt="各折单产均方根误差" style="max-width:100%" width="540" src="data:image/svg+xml;charset=utf-8,'+encodeURIComponent(data.chart)+'">'+table(["折次","样本","分类准确率","MAE (kg/ha)","RMSE (kg/ha)","R²"],rows.map(r=>
  [r.fold,r.count,(100*r.accuracy).toFixed(1)+"%",...[r.metrics.mae,r.metrics.rmse,r.metrics.r2].map(n=>n?.toFixed(3)??"—")]))+
  table(["实测类别","预测春小麦","预测冬小麦"],Object.entries(data.matrix).map(([k,v])=>[escapeHTML(k),v.春小麦||0,v.冬小麦||0]));
});
$("stretch").onchange=()=>{$("displayBands").disabled=$("displayBands").hidden=!$("stretch").checked};
$("uploadImage").onsubmit=handle(async e=>{
 const form=e.target,data=new FormData(form),file=data.get("image");
 if($("stretch").checked&&!/\.tiff?$/i.test(file.name))throw Error("仅 TIFF 支持自选显示波段");
 data.set("name",file.name);
 const result=await api("/api/catalog",data);
 form.querySelector("output").textContent="已登记影像 #"+result.image_id;
 if(panel!=="import")await inventory();
});
let vertices=[];
function plotVertices(){
 $("drawOverlay").setAttribute("viewBox","0 0 "+$("drawBase").naturalWidth+" "+$("drawBase").naturalHeight);
 $("drawOverlay").querySelector("polygon").setAttribute("points",vertices.join(" "));
 $("drawStatus").textContent="已选 "+vertices.length+" 个顶点";
}
$("drawImage").onchange=()=>{
 vertices=[];plotVertices();
 if($("drawImage").value)$("drawBase").src="/api/catalog/"+$("drawImage").value+"/preview";
 else $("drawBase").removeAttribute("src");
};
$("drawBase").onclick=e=>{if(vertices.length<128){vertices.push(pixel(e));plotVertices()}};
$("drawUndo").onclick=()=>{vertices.pop();plotVertices()};
$("drawSave").onclick=handle(async()=>{
 const polygon=await toolsApi("boundary",{image:+$("drawImage").value,points:vertices});
 const a=document.createElement("a");
 a.href=URL.createObjectURL(new Blob([JSON.stringify(polygon)],{type:"application/geo+json"}));
 a.download="survey-boundary.geojson";a.click();setTimeout(()=>URL.revokeObjectURL(a.href),2000);
});
const params=new URLSearchParams(location.search);
const panel=params.get("panel"),view=params.get("view");
const dataView=view&&["materials","samples","spatial","import","downloads"].includes(panel);
if(dataView){
 document.documentElement.classList.add("data-view");
 const css=document.createElement("link");
 css.rel="stylesheet";css.href="/data.css";document.head.append(css);
}
function labelField(control,title){
 const label=document.createElement("label");
 control.before(label);label.append(title,control);
 return label;
}
function saved(form,message){
 let note=form.querySelector("output");
 if(!note){note=document.createElement("output");note.setAttribute("role","status");form.append(note)}
 note.textContent=message;
}
async function samplePage(){
 page("assets");
 document.querySelector("header").hidden=true;
 const form=$("label-form"),section=form.closest("details");
 for(const child of $("assets").children)child.hidden=child!==section;
 section.open=true;
 const adding=view==="add"||!view;
 form.hidden=!adding;
 $("label-list").hidden=view==="add";
 const hint=section.querySelector("p");
 hint.hidden=true;
 if(!adding)return labels();
 const mask=form.elements.mask;
 labelField($("kind"),"样本类型");
 const before=labelField($("first"),"关联影像");
 const after=labelField($("second"),"后期影像");
 const tag=labelField(mask,"标签掩膜 · 同尺寸黑白 PNG");
 const reference=document.createElement("select");
 reference.id="sampleReference";
 tag.before(reference);
 const referenceLabel=labelField(reference,"掩膜来源");
 reference.onchange=()=>{
  const existing=!!reference.value;
  tag.hidden=mask.disabled=mask.hidden=existing||$("first").hidden;
 };
 labelField($("yieldUnit"),"单产单位");
 const update=$("kind").onchange;
 $("kind").onchange=()=>{
  update();
  before.hidden=$("first").hidden;
  referenceLabel.hidden=before.hidden||reference.options.length<2;
  reference.onchange();
  after.hidden=$("second").hidden;
  before.firstChild.nodeValue=after.hidden?"关联影像":"前期影像";
  if(form.querySelector("output"))form.querySelector("output").textContent="";
 };
 $("kind").onchange();
 const [rows,materials]=await Promise.all([desk("search",{}),toolsApi("materials")]);
 const options=optionsFor(rows.map(r=>[r.id,["#"+r.id,r.name,r.date&&!r.name.includes(r.date)?r.date:""].filter(Boolean).join(" · ")]));
 $("first").innerHTML=$("second").innerHTML=$("seasonImages").innerHTML=options;
 $("fieldId").innerHTML=optionsFor(materials.filter(r=>r[2]==="地块"));
 reference.innerHTML=optionsFor([["","本次上传"],...materials.filter(r=>r[2]==="参考掩膜")]);
 $("kind").onchange();
 if(!rows.length){
  saved(form,"影像库暂无可关联的影像");
  form.querySelector("button").disabled=true;
 }
}
if(panel==="import"||panel==="spatial"){
 document.querySelector("header").hidden=true;
 page("assets");
 const ids=panel==="import"?["uploadPanel"]:["find","inventory","saved"];
 for(const child of $("assets").children)child.hidden=!ids.includes(child.id);
 $("uploadPanel").open=panel==="import";
 if(panel==="spatial"){
  $("find").append($("backup"));
  $("backup").type="button";
  inventory().catch(error);
 }else if(dataView){
  const file=$("uploadImage").elements.image;
  file.accept=".tif,.tiff";$("stretch").checked=true;$("stretch").onchange();
  $("uploadImage").querySelector("p").textContent="多波段 GeoTIFF · 最大 64 MiB，最多 1600 万像素";
 }
}else if(panel==="samples"){
 samplePage().catch(error);
}else if([...$("operation").options].some(o=>o.value===panel)){
 document.querySelector("header").hidden=true;
 $("operation").parentElement.hidden=true;
 $("operation").value=panel;page("tools");
 if(panel==="materials"&&dataView){
  const form=$("materialForm"),draw=$("drawImage").closest("details");
  $("materialsPanel").querySelector("p").hidden=true;
  $("materialsList").hidden=view!=="list";
  form.hidden=view!=="add";draw.hidden=view!=="draw";draw.open=!draw.hidden;
  const kind=form.elements.namedItem("kind"),file=form.elements.namedItem("file");
  labelField(kind,"资料类别");
  const fileLabel=labelField(file,"资料文件");
  kind.onchange=()=>{
   const mask=kind.value==="参考掩膜";
   file.accept=mask?".png":".geojson,.json";
   fileLabel.firstChild.nodeValue=mask?"参考掩膜 · 黑白 PNG":"边界或线段 · WGS84 GeoJSON";
   file.value="";
  };
  kind.onchange();
 }
 loadTools().catch(error);
}else inputs().catch(error);
