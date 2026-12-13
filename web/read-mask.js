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

async function compareMasksOnServer(files,colors) {
  // Validate the uploaded pixel format before server-side classification.
  for (const file of files) await readMask(file);
  const body=new FormData();
  body.append('first',files[0]); body.append('second',files[1]);
  const res=await fetch('/api/masks/compare',{method:'POST',body});
  if(!res.ok) throw Error('请检查两幅二值掩膜的尺寸与文件大小。');
  const image=new ImageData(Number(res.headers.get('X-Width')),Number(res.headers.get('X-Height')));
  const classes=new Uint8Array(await res.arrayBuffer());
  for(let i=0;i<classes.length;i++) {
    image.data.set(colors[classes[i]],4*i);
    image.data[4*i+3]=255;
  }
  return {image,counts:colors.map((_,i)=>Number(res.headers.get('X-Class-'+i))),regions:Number(res.headers.get('X-Regions'))};
}
