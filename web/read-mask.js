async function readMask(file) {
  const bitmap = await createImageBitmap(file);
  try {
    if (bitmap.width * bitmap.height > 16000000) throw Error('请选择 1600 万像素以内的掩膜。');
    const canvas = document.createElement('canvas');
    canvas.width = bitmap.width;
    canvas.height = bitmap.height;
    const ctx = canvas.getContext('2d');
    ctx.drawImage(bitmap, 0, 0);
    const raster = ctx.getImageData(0, 0, canvas.width, canvas.height);
    for (let i=0; i<raster.data.length; i+=4) {
      const [r,g,b,a] = raster.data.subarray(i,i+4);
      if ((r!==0 && r!==255) || r!==g || r!==b || a!==255) throw Error('请使用黑白二值掩膜。');
    }
    return raster;
  } finally {bitmap.close();}
}
