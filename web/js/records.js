const archivePrefix = 'rs-survey-v1/';
async function persistSurvey(record) {
  const response = await fetch('/api/surveys', {method:'POST', body:new URLSearchParams({
    id:record.id,record:JSON.stringify(record),review:record.review || ''
  })});
  if (!response.ok) throw Error('服务器未能保存调查记录');
}
async function saveAnalysis(method, inputs, summary) {
  const record = {id:crypto.randomUUID(),time:new Date().toISOString(),method,inputs,summary,review:''};
  try {
    await persistSurvey(record);
    return '统计已归档。';
  } catch {
    try {
      localStorage.setItem(archivePrefix+record.id,JSON.stringify(record));
      return '已暂存在浏览器，打开成果归档时重试同步。';
    } catch { return '归档失败，请保留本次结果。'; }
  }
}
