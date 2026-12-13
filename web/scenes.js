const labels = {
            Forest: '森林', River: '河流', Highway: '公路', AnnualCrop: '一年生作物',
            SeaLake: '海洋或湖泊', HerbaceousVegetation: '草本植被', Industrial: '工业区',
            Residential: '住宅区', PermanentCrop: '多年生作物', Pasture: '牧场'
          };
const get = id => document.getElementById(id);
get('review').onchange = () => {
  for (const row of get('rows').rows) row.hidden = get('review').checked && row.dataset.review === 'false';
};
get('batch').onsubmit = async event => {
  event.preventDefault();
  const files = Array.from(get('files').files);
  const button = event.target.querySelector('button');
  button.disabled = true;
  get('rows').replaceChildren();
  get('distribution').textContent = '';
  const counts = new Map();
  let done = 0;
  let failures = 0;
  try {
    for (const file of files) {
      get('progress').textContent = '正在分类 ' + (done + 1) + ' / ' + files.length;
      let cells;
      let review = true;
      try {
        const form = new FormData();
        form.append('image', file);
        const response = await fetch('/api/images/land-cover', {method: 'POST', body: form});
        if (!response.ok) throw new Error(response.status === 422 ? '请核对格式与尺寸' : '请求失败 ' + response.status);
        const [first, second] = (await response.json()).predictions;
        const gap = (first.probability - second.probability) * 100;
        review = gap < 20;
        const describe = item => labels[item.label] + ' ' + (100 * item.probability).toFixed(1) + '%';
        cells = [file.name, describe(first), describe(second), gap.toFixed(1) + ' 个百分点', review ? '待复核' : '可抽查'];
        counts.set(first.label, (counts.get(first.label) || 0) + 1);
      } catch (error) {
        failures++;
        cells = [file.name, '—', '—', '—', error.message];
      }
      const row = get('rows').insertRow();
      row.dataset.review = String(review);
      row.hidden = get('review').checked && !review;
      for (const value of cells) row.insertCell().textContent = value;
      done++;
    }
    get('distribution').textContent = Array.from(counts, ([label, count]) => labels[label] + ' ' + count + ' 张').join(' · ');
    get('progress').textContent = '已分类 ' + (done - failures) + ' 张，失败 ' + failures + ' 张。';
    if (done > failures) {
      const details = Array.from(get('rows').rows, row => Array.from(row.cells, c=>c.textContent).join(' · '));
      get('progress').textContent += await saveAnalysis('EuroSAT 场景调查', files.map(f=>f.name), details.join('\n'));
    }
  } finally {
    button.disabled = false;
  }
};