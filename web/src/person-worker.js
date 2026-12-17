// ONNX Runtime Web is prefixed only in the optional, isolated SFace worker.
let session;
const side=112, plane=side*side;
const target=[[38.2946,51.6963],[73.5318,51.5014],[56.0252,71.7366],[41.5493,92.3655],[70.7299,92.2041]];
const ctx=new OffscreenCanvas(side,side).getContext("2d",{willReadFrequently:true});
const mean = points => [0,1].map(i=>points.reduce((sum,p)=>sum+p[i],0)/points.length);
const [cx,cy]=mean(target);

async function describe(frame,points) {
  const pt=id=>[points[id*2]*frame.width,points[id*2+1]*frame.height];
  const src=[mean([pt(33),pt(133)]),mean([pt(263),pt(362)]),pt(1),pt(61),pt(291)];
  const span=Math.hypot(src[0][0]-src[1][0],src[0][1]-src[1][1]);
  if (!(span>=17)) return null;
  // Fit the same five-point similarity transform as the desktop SFace path.
  const [mx,my]=mean(src);
  let re=0,im=0,scale=0;
  for(let i=0;i<5;i++){
    const x=target[i][0]-cx,y=target[i][1]-cy,u=src[i][0]-mx,v=src[i][1]-my;
    re+=x*u+y*v; im+=x*v-y*u; scale+=x*x+y*y;
  }
  re/=scale; im/=scale;
  for(let i=0;i<5;i++){
    const x=target[i][0]-cx,y=target[i][1]-cy;
    if(!(Math.hypot(mx+re*x-im*y-src[i][0],my+im*x+re*y-src[i][1])<.32*span))return null;
  }
  const d=re*re+im*im;
  if(!(d>0))return null;
  ctx.resetTransform();
  ctx.clearRect(0,0,side,side);
  ctx.setTransform(re/d,-im/d,im/d,re/d,cx-(re*mx+im*my)/d,cy+(im*mx-re*my)/d);
  ctx.drawImage(frame,0,0);
  const rgba=ctx.getImageData(0,0,side,side).data;
  let valid=0;
  const rgb=new Float32Array(plane*3);
  for(let i=0;i<plane;i++){
    if(rgba[4*i+3]===255)valid++;
    for(let c=0;c<3;c++)rgb[c*plane+i]=rgba[4*i+c];
  }
  if(valid<plane*.82)return null;
  const input = new ort.Tensor("float32",rgb,[1,3,side,side]);
  const outputs=await session.run({[session.inputNames[0]]:input});
  const vec=outputs[session.outputNames[0]].data;
  const norm=Math.hypot(...vec);
  if(vec.length!==128 || !Number.isFinite(norm) || norm<1e-5)return null;
  // A sparse luma check lets the renderer reject stale strokes immediately
  // across a hard cut, even before the next identification job completes.
  const check=[];
  for (const y of [30,50,72,92]) for (const x of [25,44,66,86]) {
    const i=4*(y*side+x);
    check.push((mx+re*(x-cx)-im*(y-cy))/frame.width,
      (my+im*(x-cx)+re*(y-cy))/frame.height,
      (rgba[i]+2*rgba[i+1]+rgba[i+2])/1020);
  }
  return {descriptor:vec.map(v=>v/norm),check};
}

self.onmessage=async ({data})=>{
  try {
    if (data.model) {
      ort.env.logLevel="error";
      ort.env.wasm.numThreads=1;
      ort.env.wasm.proxy=false;
      ort.env.wasm.simd=true;
      ort.env.wasm.wasmPaths={"ort-wasm-simd.wasm":data.wasm};
      session=await ort.InferenceSession.create(new Uint8Array(data.model), {executionProviders:["wasm"],logSeverityLevel:3});
      self.postMessage({ready:true});
      return;
    }
    const features=[];
    for(const points of data.faces)features.push(await describe(data.bitmap,points));
    self.postMessage({features:features.map(item=>item?.descriptor),checks:features.map(item=>item?.check)});
  } catch(error) {
    self.postMessage({error:error.name || "Error"});
  } finally {
    data.bitmap?.close();
  }
};
