const select = (id) => document.getElementById(id);
const notice = select('notice');
const register = select('register');
const filter = select('filter');
const viewer = select('viewer');
const base = select('base');
const overlay = select('overlay');
const opacity = select('opacity');
const analyze = select('analyze');
const taskForm = select('task-form');
const taskMethod = select('task-method');
const taskThreshold = select('task-threshold');
const taskMinRegion = select('task-min-region');
const taskFilter = select('task-filter');
const exportTasks = select('export-tasks');
let taskList = [];

taskMethod.addEventListener('change', () => {
  const manual = taskMethod.value === 'manual';
  select('task-threshold-label').hidden = !manual;
  taskThreshold.disabled = !manual;
});

function taskMethodName(task) {
  if (task.requested_threshold === 'buildings') return '建筑物提取（Panoptes v1）';
  return task.requested_threshold === 'auto' ? 'Otsu' : '手动';
}

function csvField(value) {
  let text = String(value);
  if (/^\s*[=+@\-\t\r\n]/.test(text)) text = "'" + text;
  return '"' + text.replaceAll('"', '""') + '"';
}

exportTasks.addEventListener('click', () => {
  const columns = ['任务编号', '影像编号', '影像名称', '时间（UTC）', '算法',
    '实际阈值', '最小区域像素', '连通区域数', '前景像素', '总像素', '前景占比（%）'];
  const rows = taskList.filter((task) => task.state === 'completed').map((task) => [
    task.task_id, task.image_id, task.name, task.created, taskMethodName(task), task.requested_threshold === 'buildings' ? '' : task.threshold,
    task.min_region, task.regions, task.white, task.total, (100 * task.white / task.total).toFixed(2),
  ]);
  const csv = [columns, ...rows].map((row) => row.map(csvField).join(',')).join('\r\n');
  const url = URL.createObjectURL(new Blob(['\ufeff', csv], { type: 'text/csv;charset=utf-8' }));
  const link = document.createElement('a');
  link.href = url;
  link.download = 'catalog-task-results.csv';
  document.body.append(link);
  link.click();
  link.remove();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
});
const download = select('result-download');
const labels = { queued: '排队', running: '运行中', completed: '完成', failed: '失败' };

const layerToggle = select('show-layer');
const evaluation = select('evaluation');
const evaluationForm = select('evaluate');
const evaluationStatus = select('evaluation-status');
let prediction;
let currentImage;
let selection = 0;
let loadingTasks = false;
let taskSnapshot = '';

async function request(url, options) {
  const response = await fetch(url, { cache: 'no-store', ...options });
  if (!response.ok) {
    const error = await response.json().catch(() => ({}));
    throw new Error(error.error || 'HTTP ' + response.status);
  }
  return response.json();
}

function actionButton(text, label, action) {
  const button = document.createElement('button');
  button.type = 'button';
  button.textContent = text;
  button.setAttribute('aria-label', label);
  button.onclick = () => action().catch(showError);
  return button;
}

function showError(error) {
  notice.textContent = '操作失败：' + error.message;
}

const quality = select('image-quality');
const qualityOutput = select('quality-output');
quality.addEventListener('toggle', async () => {
  if (!quality.open || !currentImage || qualityOutput.textContent) return;
  const token = selection;
  qualityOutput.textContent = '正在检测…';
  try {
    const response = await fetch('/api/catalog/' + currentImage.image_id + '/quality');
    const q = await response.json();
    if (token !== selection) return;
    if (!response.ok) throw new Error(q.error);
    const percent = v => v == null ? '未知' : (100 * v).toFixed(1) + '%';
    qualityOutput.textContent = [
      q.width + ' × ' + q.height, '波段 ' + (q.bands ?? '未知'),
      '空间参考 ' + (q.referenced == null ? '未知' : q.referenced ? '有' : '无'),
      '有效像素 ' + percent(q.validFraction), '预览亮度 ' + q.mean.toFixed(1),
      '对比度 ' + q.contrast.toFixed(1), '信息熵 ' + q.entropy.toFixed(2) + ' bit',
      '拉普拉斯方差 ' + (q.sharpness?.toFixed(2) ?? '未知'),
      '暗像素 (≤5) ' + percent(q.dark), '亮像素 (≥250) ' + percent(q.bright)
    ].join(' · ');
  } catch (error) {
    if (token === selection) qualityOutput.textContent = error.message || '检测失败';
  }
});

function showImage(image) {
  quality.open = false;
  quality.hidden = !!image.task_id;
  qualityOutput.textContent = '';
  selection += 1;
  currentImage = image;
  prediction = undefined;
  evaluation.hidden = true;
  evaluationForm.reset();
  evaluationStatus.textContent = '';
  select('layer-control').hidden = true;
  layerToggle.checked = true;
  select('viewer-title').textContent = image.name;
  select('metrics').textContent = '';
  select('footprint').hidden = true;
  select('resolution').value = '';
  base.src = image.preview_url || '/api/catalog/' + image.image_id + '/preview';
  overlay.hidden = true;
  select('opacity-label').hidden = true;
  select('legend').hidden = true;
  download.hidden = true;
  viewer.hidden = false;
  viewer.scrollIntoView({ block: 'nearest' });
}

async function showResult(task) {
  showImage(task);
  const token = selection;
  const mask = new Image();
  mask.src = task.result_url;
  await Promise.all([mask.decode(), base.decode()]);
  if (token !== selection) return;
  if (mask.naturalWidth !== base.naturalWidth || mask.naturalHeight !== base.naturalHeight) {
    throw new Error('结果与原图的像素尺寸不一致。');
  }

  overlay.width = mask.naturalWidth;
  overlay.height = mask.naturalHeight;
  const context = overlay.getContext('2d');
  context.drawImage(mask, 0, 0);
  const pixels = context.getImageData(0, 0, overlay.width, overlay.height);
  const foreground = new Uint8Array(pixels.data.length / 4);
  for (let i = 0; i < pixels.data.length; i += 4) {
    const alpha = pixels.data[i];
    foreground[i / 4] = alpha === 255 ? 1 : 0;
    pixels.data[i] = 27;
    pixels.data[i + 1] = 224;
    pixels.data[i + 2] = 170;
    pixels.data[i + 3] = alpha;
  }
  context.putImageData(pixels, 0, 0);
  overlay.style.opacity = opacity.value / 100;
  overlay.hidden = false;
  prediction = { foreground, width: overlay.width, height: overlay.height };
  select('layer-control').hidden = false;
  evaluation.hidden = false;
  select('opacity-label').hidden = false;
  const legend = select('legend');
  legend.lastChild.textContent = task.requested_threshold === 'buildings'
    ? ' 模型预测的建筑物区域。' : ' 阈值分割保留区域。';
  legend.hidden = false;
  download.href = task.result_url;
  download.download = 'task-' + task.task_id + '-mask.png';
  download.hidden = false;
  if (task.requested_threshold === 'buildings') {
    select('footprint').hidden = false;
    const resolution = select('resolution');
    const updateArea = () => {
      const size = resolution.valueAsNumber;
      const area = task.white * size * size;
      select('estimate').textContent = size > 0 && Number.isFinite(area)
        ? '预测建筑覆盖约 ' + area.toLocaleString('zh-CN', {maximumFractionDigits: 2}) + ' 平方米'
        : '填写分辨率后，可将掩膜像素换算成平方米。';
    };
    resolution.oninput = updateArea;
    updateArea();
  }
  const percentage = (100 * task.white / task.total).toFixed(1);
  select('metrics').textContent = '任务 #' + task.task_id + ' · ' + taskMethodName(task) + (task.requested_threshold === 'buildings' ? '' : '阈值 ' + task.threshold)
    + ' · 最小区域 ' + task.min_region + ' 像素'
    + ' · ' + task.regions + ' 个连通区域 · 像素占比 ' + percentage + '%';
}

layerToggle.addEventListener('change', () => {
  overlay.hidden = !layerToggle.checked;
});

function compareMasks(foreground, reference) {
  let intersection = 0;
  let union = 0;
  let combined = 0;
  for (let i = 0; i < foreground.length; ++i) {
    const offset = 4 * i;
    const value = reference[offset];
    if ((value !== 0 && value !== 255) || reference[offset + 1] !== value
        || reference[offset + 2] !== value || reference[offset + 3] !== 255) {
      throw new Error('参考掩膜必须使用纯黑背景和纯白前景，且不能带透明像素。');
    }
    const predicted = foreground[i];
    const expected = value === 255 ? 1 : 0;
    intersection += predicted * expected;
    union += Math.max(predicted, expected);
    combined += predicted + expected;
  }
  return { intersection, union, iou: union ? intersection / union : null,
    dice: combined ? 2 * intersection / combined : null };
}

evaluationForm.addEventListener('submit', async (event) => {
  event.preventDefault();
  const token = selection;
  const currentPrediction = prediction;
  const file = select('reference').files[0];
  if (!currentPrediction || !file) return;
  if (file.size > 10 * 1024 * 1024) {
    evaluationStatus.textContent = '参考文件超过 10 MB。';
    return;
  }
  const url = URL.createObjectURL(file);
  const reference = new Image();
  event.submitter.disabled = true;
  evaluationStatus.textContent = '正在比较掩膜…';
  try {
    reference.src = url;
    await reference.decode();
    if (token !== selection) return;
    if (reference.naturalWidth !== currentPrediction.width || reference.naturalHeight !== currentPrediction.height) {
      throw new Error('参考掩膜的宽高必须与分割结果一致。');
    }
    const canvas = document.createElement('canvas');
    canvas.width = currentPrediction.width;
    canvas.height = currentPrediction.height;
    const context = canvas.getContext('2d');
    context.drawImage(reference, 0, 0);
    const pixels = context.getImageData(0, 0, canvas.width, canvas.height).data;
    const score = compareMasks(currentPrediction.foreground, pixels);
    evaluationStatus.textContent = score.iou === null
      ? '两张掩膜都没有前景，IoU 和 Dice 未定义。'
      : 'IoU ' + (100 * score.iou).toFixed(1) + '% · Dice ' + (100 * score.dice).toFixed(1)
        + '% · 交集 ' + score.intersection + ' 像素 · 并集 ' + score.union + ' 像素';
  } catch (error) {
    if (token === selection) evaluationStatus.textContent = '比较失败：' + error.message;
  } finally {
    event.submitter.disabled = false;
    URL.revokeObjectURL(url);
  }
});

opacity.addEventListener('input', () => {
  overlay.style.opacity = opacity.value / 100;
});

async function deleteImage(image) {
  if (!window.confirm('删除「' + image.name + '」及其关联任务和结果？此操作无法撤销。')) return;
  await request('/api/catalog/' + image.image_id, { method: 'DELETE' });
  if (currentImage?.image_id === image.image_id) {
    ++selection;
    currentImage = undefined;
    prediction = undefined;
    viewer.hidden = true;
    base.removeAttribute('src');
  }
  notice.textContent = '已删除「' + image.name + '」及其关联任务。';
  await Promise.all([loadImages(), loadTasks()]);
}

function editImage(image) {
  const editor = select('edit-image');
  const form = select('edit-image-form');
  form.dataset.imageId = image.image_id;
  form.elements.namedItem('name').value = image.name;
  form.elements.area.value = image.area;
  form.elements.date.value = image.date;
  editor.showModal();
}

select('edit-cancel').addEventListener('click', () => select('edit-image').close());
select('edit-image-form').addEventListener('submit', async (event) => {
  event.preventDefault();
  const form = event.currentTarget;
  event.submitter.disabled = true;
  try {
    const formData = new FormData(form);
    await request('/api/catalog/' + form.dataset.imageId, { method: 'PATCH', body: formData });
    select('edit-image').close();
    if (currentImage?.image_id === Number(form.dataset.imageId)) {
      currentImage.name = formData.get('name');
      select('viewer-title').textContent = currentImage.name;
    }
    notice.textContent = '已更新影像信息。';
    await Promise.all([loadImages(), loadTasks()]);
  } catch (error) {
    select('edit-status').textContent = '保存失败：' + error.message;
  } finally {
    event.submitter.disabled = false;
  }
});
select('edit-image').addEventListener('close', () => { select('edit-status').textContent = ''; });

const viewMode=new URLSearchParams(location.search).get('panel') || 'assets';
async function renameCode(kind,id,oldCode) {
  const code=prompt('输入自定义编号，例如 WHU-01。系统编号保留 # 前缀。',oldCode || '');
  if(!code || !code.trim()) return;
  const form=new FormData();form.append('code',code.trim());
  const response=await fetch('/api/'+kind+'/'+id+'/code',{method:'PATCH',body:form});
  if(!response.ok) throw Error(response.status===409?'该编号已被使用。':'编号保存失败。');
  if(kind==='catalog') await loadImages(); else await loadTasks();
}
async function loadImages() {
  const images = await request('/api/catalog?' + new URLSearchParams(new FormData(filter)));
  images.sort((left, right) => left.image_id - right.image_id);
  select('images').replaceChildren();
  select('empty-images').hidden = images.length > 0;
  for (const image of images) {
    const row = document.createElement('li');
    const copy = document.createElement('div');
    copy.className = 'asset-copy';
    const title = document.createElement('strong');
    title.textContent = image.name;
    const meta = document.createElement('small');
    meta.textContent = [image.code || '#' + image.image_id, image.area, image.date].filter(Boolean).join(' · ');
    copy.append(title, meta);
    row.append(copy);
    const actions = document.createElement('div');
    actions.className = 'actions';
    actions.append(
      actionButton('查看影像', '查看影像 ' + image.name, async () => showImage(image)),
    );
    if(viewMode==='assets') actions.append(
      actionButton('改编号','修改影像编号',()=>renameCode('catalog',image.image_id,image.code)),
      actionButton('编辑', '编辑影像 ' + image.name, async () => editImage(image)),
      actionButton('删除', '删除影像 ' + image.name, () => deleteImage(image))
    );
    if(viewMode==='assets') actions.lastElementChild.className = 'secondary danger';
    row.append(actions);
    select('images').append(row);
  }
  return images;
}

async function loadTasks() {
  if (dataLibrary) return;
  if (loadingTasks) return;
  loadingTasks = true;
  try {
    const tasks = await request('/api/tasks');
    const snapshot = JSON.stringify(tasks);
    if (snapshot === taskSnapshot) return;
    taskSnapshot = snapshot;
    taskList = tasks;
    renderTasks();
  } finally {
    loadingTasks = false;
  }
}

function renderTasks() {
  const layers=viewMode==="layers";
  const visibleTasks = taskList.filter(t=>!layers || t.result_url).filter((task) => !taskFilter.value || task.state === taskFilter.value);
  select('tasks').replaceChildren();
  select('empty-tasks').hidden = visibleTasks.length > 0;
  exportTasks.hidden = !taskList.some((task) => task.state === 'completed');
  for (const task of visibleTasks) {
    const row = document.createElement('li');
    const summary = document.createElement('span');
    summary.textContent = (task.code || '#'+task.task_id) + ' · ' + task.name
      + ' · ' + taskMethodName(task) + ' · ' + labels[task.state] + (task.error ? ' · ' + task.error : '');
    row.append(summary);
    if(viewMode==='jobs'){
      row.append(actionButton('改编号','修改任务编号',()=>renameCode('tasks',task.task_id,task.code)));
      const remove=actionButton('删除','删除任务',async()=>{
        if(!confirm('删除此任务及其结果图层？原始影像将保留。')) return;
        await request('/api/tasks/'+task.task_id,{method:'DELETE'});
        await loadTasks();
      });
      remove.disabled=task.state==='running';
      row.append(remove);
    }
    if(layers) summary.textContent=task.name+' · '+taskMethodName(task)+' · '+(task.code || '#'+task.task_id);
    if (layers && task.result_url) {
      row.append(actionButton('打开结果', '打开任务 ' + task.task_id + ' 的结果', () => showResult(task)));
    }
    select('tasks').append(row);
  }
}

taskFilter.addEventListener('change', renderTasks);

register.addEventListener('submit', async (event) => {
  event.preventDefault();
  const form = new FormData(register);
  const files = form.getAll('image');
  const errors = [];
  let uploaded = 0;
  let last;
  event.submitter.disabled = true;
  try {
    for (const file of files) {
      const entry = new FormData(register);
      entry.set('image',file);
      entry.set('name',files.length===1 && form.get('name') ? form.get('name') : file.name);
      try {
        if(file.size>10*1024*1024) throw Error('超过 10 MB');
        last=await request('/api/catalog',{method:'POST',body:entry});
        uploaded++;
      } catch(error){errors.push(file.name+' · '+error.message);}
    }
    register.reset();
    filter.reset();
    const images=await loadImages();
    const added=last && images.find(i=>i.image_id===last.image_id);
    if(added) showImage(added);
    notice.textContent='已登记 '+uploaded+' 张。'+errors.join('；');
  } catch(error){showError(error);} finally {
    event.submitter.disabled = false;
  }
});

filter.addEventListener('submit', (event) => {
  event.preventDefault();
  loadImages().catch(showError);
});

taskForm.addEventListener('submit', async (event) => {
  event.preventDefault();
  if (!currentImage || analyze.disabled) return;
  analyze.disabled = true;
  try {
    const settings = new URLSearchParams({
      threshold: taskMethod.value === 'manual' ? taskThreshold.value : taskMethod.value,
      min_region: taskMinRegion.value,
    });
    const task = await request('/api/catalog/' + currentImage.image_id + '/tasks?' + settings, { method: 'POST' });
    taskFilter.value = '';
    renderTasks();
    notice.textContent = '已提交任务 #' + task.task_id;
    await loadTasks();
  } catch (error) {
    showError(error);
  } finally {
    analyze.disabled = false;
  }
});

const dataLibrary=window.parent!==window && viewMode==="assets";
const libraryTab=new URLSearchParams(location.search).get("view");
if(dataLibrary && libraryTab){
  document.documentElement.classList.add("data-view");
  const css=document.createElement("link");
  css.rel="stylesheet";css.href="/data.css";document.head.append(css);
  select("register").closest("section").hidden=libraryTab!=="upload";
  filter.closest("section").hidden=libraryTab!=="list";
  select("register-image").previousElementSibling.hidden=true;
}
if(!dataLibrary||libraryTab!=="upload")loadImages().catch(showError);
if(!dataLibrary){
  loadTasks().catch(showError);
  setInterval(() => loadTasks().catch(showError), 2000);
}
