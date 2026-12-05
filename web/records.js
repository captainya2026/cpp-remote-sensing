const archivePrefix = 'rs-survey-v1/';
function saveAnalysis(method, inputs, summary) {
  const record = {id:crypto.randomUUID(), time:new Date().toISOString(), method, inputs, summary, review:''};
  try {
    localStorage.setItem(archivePrefix + record.id, JSON.stringify(record));
    return '统计已归档。';
  } catch {
    return '浏览器存储不可用，本次统计未归档。';
  }
}
