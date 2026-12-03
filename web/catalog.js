const select = (id) => document.getElementById(id);
const notice = select('notice');
const register = select('register');
const filter = select('filter');
const viewer = select('viewer');
const base = select('base');
const overlay = select('overlay');
const opacity = select('opacity');
const analyze = select('analyze');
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

function showImage(image) {
  selection += 1;
  currentImage = image;
  prediction = undefined;
  evaluation.hidden = true;
  evaluationForm.reset();
  evaluationStatus.textContent = '';
  select('layer-control').hidden = true;
  layerToggle.checked = true;
  select('viewer-title').textContent = image.name + '（影像 #' + image.image_id + '）';
  select('metrics').textContent = '';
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
  select('legend').hidden = false;
  download.href = task.result_url;
  download.download = 'task-' + task.task_id + '-mask.png';
  download.hidden = false;
  const percentage = (100 * task.white / task.total).toFixed(1);
  select('metrics').textContent = '任务 #' + task.task_id + ' · 阈值 ' + task.threshold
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

async function loadImages() {
  const images = await request('/api/catalog?' + new URLSearchParams(new FormData(filter)));
  select('images').replaceChildren();
  select('empty-images').hidden = images.length > 0;
  for (const image of images) {
    const row = document.createElement('li');
    row.textContent = '#' + image.image_id + ' ' + image.name
      + (image.area ? ' · ' + image.area : '') + (image.date ? ' · ' + image.date : '');
    row.append(actionButton('查看影像', '查看影像 ' + image.name, async () => showImage(image)));
    select('images').append(row);
  }
  return images;
}

async function loadTasks() {
  if (loadingTasks) return;
  loadingTasks = true;
  try {
    const tasks = await request('/api/tasks');
    const snapshot = JSON.stringify(tasks);
    if (snapshot === taskSnapshot) return;
    taskSnapshot = snapshot;
    select('tasks').replaceChildren();
    select('empty-tasks').hidden = tasks.length > 0;
    for (const task of tasks) {
      const row = document.createElement('li');
      row.textContent = '#' + task.task_id + ' · 影像 #' + task.image_id + ' ' + task.name
        + ' · Otsu · ' + labels[task.state] + (task.error ? ' · ' + task.error : '');
      if (task.result_url) {
        row.append(actionButton('打开结果', '打开任务 ' + task.task_id + ' 的结果', () => showResult(task)));
      }
      select('tasks').append(row);
    }
  } finally {
    loadingTasks = false;
  }
}

register.addEventListener('submit', async (event) => {
  event.preventDefault();
  const form = new FormData(register);
  if (form.get('image').size > 10 * 1024 * 1024) {
    showError(new Error('文件超过 10 MB。'));
    return;
  }
  event.submitter.disabled = true;
  try {
    const image = await request('/api/catalog', { method: 'POST', body: form });
    notice.textContent = '已登记影像 #' + image.image_id;
    register.reset();
    filter.reset();
    const images = await loadImages();
    const registered = images.find((entry) => entry.image_id === image.image_id);
    if (registered) showImage(registered);
  } catch (error) {
    showError(error);
  } finally {
    event.submitter.disabled = false;
  }
});

filter.addEventListener('submit', (event) => {
  event.preventDefault();
  loadImages().catch(showError);
});

analyze.addEventListener('click', async () => {
  if (!currentImage || analyze.disabled) return;
  analyze.disabled = true;
  try {
    const task = await request('/api/catalog/' + currentImage.image_id + '/tasks', { method: 'POST' });
    notice.textContent = '已提交任务 #' + task.task_id;
    await loadTasks();
  } catch (error) {
    showError(error);
  } finally {
    analyze.disabled = false;
  }
});

loadImages().catch(showError);
loadTasks().catch(showError);
setInterval(() => loadTasks().catch(showError), 2000);
