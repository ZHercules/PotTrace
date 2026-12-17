import { faceGeometry } from "./geometry.js";

function local(point, size, i) {
  return [point[2*i]*size.width, point[2*i+1]*size.height];
}

function brush(stroke, geometry, points, size) {
  const { index, u, v, radius, power, tool } = stroke;
  const [x,y] = local(points,size,index);
  const c = Math.cos(geometry.head[3]), s = Math.sin(geometry.head[3]);
  const scale = geometry.span * power;
  return { x, y, r:radius*geometry.span, dx:(u*c-v*s)*scale, dy:(v*c+u*s)*scale, power, tool };
}

export function correct(points, size, edits) {
  if (!edits.some(e => e.tool === "correct")) return points;
  const result = points.slice();
  const frame = faceGeometry(points,size);
  for (const edit of edits) {
    if (edit.tool !== "correct") continue;
    const {x,y,dx,dy,r} = brush(edit, frame, result, size);
    for (let i = 0; i < result.length; i += 2) {
      const d = Math.hypot(result[i]*size.width-x,result[i+1]*size.height-y);
      const weight = Math.max(0,1-d/r) ** 2;
      result[i] += weight*dx/size.width;
      result[i+1] += weight*dy/size.height;
    }
  }
  return result;
}

export function decorate(region, points, geometry, size, settings) {
  const { width, height } = size;
  const brushes = [], pushes = [];
  let protection;
  for (const edit of settings.edits) {
    const { x,y,dx,dy,r,power,tool } = brush(edit, geometry, points, size);
    if (tool === "correct") continue;
    if (tool === "protect" || tool === "restore") {
      protection ??= new OffscreenCanvas(width,height).getContext("2d");
      protection.globalCompositeOperation = tool === "protect" ? "source-over" : "destination-out";
      const gradient = protection.createRadialGradient(x,y,0,x,y,r);
      gradient.addColorStop(0,"rgba(0,0,0," + power + ")");
      gradient.addColorStop(1,"transparent");
      protection.fillStyle = gradient;
      protection.fillRect(x-r,y-r,2*r,2*r);
    } else {
      brushes.push(x,y,r,tool === "grow" ? -.35*power : tool === "shrink" ? .35*power : 0);
      pushes.push(tool === "push" ? -dx : 0, tool === "push" ? -dy : 0);
    }
  }
  if (protection) {
    const ctx = region.mask.getContext("2d");
    ctx.globalCompositeOperation = "destination-out";
    ctx.drawImage(protection.canvas,0,0);
  }
  return { ...region, geometry, points, brushes, pushes };
}

// Store a landmark index and a displacement in eye-width units, never screen coordinates.
export function createEditor(canvas) {
  let current, drag;
  function position(event) {
    const r = canvas.getBoundingClientRect();
    const style = getComputedStyle(canvas);
    const { width, height } = current.size;
    const ratio = [r.width/width,r.height/height];
    const fit = style.objectFit;
    const scale = fit === "cover" ? Math.max(...ratio) : Math.min(...ratio);
    const [px,py] = style.objectPosition.split(" ");
    function origin(value, gap) {
      return value.endsWith("%") ? parseFloat(value)*gap/100 : parseFloat(value);
    }
    const sx = fit === "fill" ? ratio[0] : scale, sy = fit === "fill" ? ratio[1] : scale;
    return [(event.clientX-r.left-origin(px,r.width-width*sx))/sx,
      (event.clientY-r.top-origin(py,r.height-height*sy))/sy];
  }
  function nearest(x,y) {
    let best=Infinity, hit;
    for (const region of current.faces) {
      for (let i=0;i<region.display.length/2;i++) {
        const [a,b]=local(region.display,current.size,i);
        const d=Math.hypot(x-a,y-b);
        if (d < best && d < region.geometry.span*.38) { best=d; hit={region,index:i}; }
      }
    }
    return hit;
  }
  canvas.onpointermove = event => {
    if (current && !drag) current.mark(nearest(...position(event)));
  };
  canvas.onpointerleave = () => current?.mark(null);
  canvas.oncontextmenu = e => { if (current) { e.preventDefault(); drag=null; } };
  canvas.onpointerdown = event => {
    if (!current || event.button !== 0) { drag = null; return; }
    const { settings } = current;
    const [x,y] = position(event);
    const hit=nearest(x,y);
    if (!hit) return;
    const { region,index } = hit;
    current.mark(hit);
    event.stopPropagation();
    canvas.setPointerCapture(event.pointerId);
    drag = { x,y,index, geometry:region.geometry, settings, letter:region.letter };
  };
  canvas.onlostpointercapture = canvas.onpointercancel = () => { drag = null; };
  canvas.onpointerup = event => {
    if (!current || !drag || event.button !== 0) return;
    event.stopPropagation();
    const { x,y,index,geometry,settings,letter } = drag;
    drag = null;
    const [endX,endY] = position(event);
    const dx = endX-x, dy = endY-y;
    const c = Math.cos(geometry.head[3]), s = Math.sin(geometry.head[3]);
    const scale = Math.max(geometry.span,Math.hypot(dx,dy)*3);
    if (settings.sync && !current.faces.some(f=>f.letter===letter)) return;
    settings.commit({ index, u:(dx*c+dy*s)/scale, v:(dy*c-dx*s)/scale,
      radius:settings.size/100, power:settings.power/100, tool:settings.tool },letter);
  };
  canvas.onclick = event => { if (current) event.stopPropagation(); };
  return (faces, size, settings, mark) => {
    const wasActive=!!current;
    current = faces?.length && settings.editing ? {faces,size,settings,mark} : null;
    if (!current) drag = null;
    if (wasActive===!!current) return;
    canvas.style.pointerEvents = current ? "auto" : "none";
    canvas.style.touchAction = current ? "none" : "auto";
    canvas.style.cursor = current ? "crosshair" : "";
  };
}
