// The shader samples source pixels at output + displacement. Invert that
// local mapping for both the displayed wireframe and the retouch hit test.
const ramp = (lo,hi,x) => {
  const t = Math.min(1,Math.max(0,(x-lo)/(hi-lo)));
  return t*t*(3-2*t);
};
const band = (a,b,x) => 1-ramp(a,b,x);
const limit = x => Math.max(-.035,Math.min(.035,x));

export function displayPoints(region, size, settings) {
  const { points, geometry:g, brushes, pushes } = region;
  const { width:w, height:h } = size;
  if (!(settings.slim || settings.eyes || settings.smallFace || settings.smallHead || brushes.length)) return points;
  const result = points.slice();
  const [cx,cy,r,angle] = g.head;
  const c = Math.cos(angle), s = Math.sin(angle);
  const scale = g.confidence/100;
  for (let i=0;i<points.length;i+=2) {
    const sx=points[i]*w, sy=points[i+1]*h;
    let x=sx,y=sy;
    for (let k=0;k<6;k++) {
      const dx=x-cx, dy=y-cy, u=(c*dx+s*dy)/r, v=(c*dy-s*dx)/r;
      const head=.00155*settings.smallHead*band(1.18,2.28,Math.hypot(u,(v+.28)*.82))*band(1,1.8,v);
      const face=.15*settings.smallFace*scale*band(.65,1.58,Math.hypot(u,.855*v))*
        band(.92,1.45,v)*ramp(.12,.79,Math.abs(u)+.5*Math.abs(v));
      const j=u<0 ? 0 : 2;
      const ex=x-g.eyes[j],ey=y-g.eyes[j+1];
      const eye=band(.05,.36,Math.hypot(ex,ey)/g.span);
      const jaw=Math.sign(u)*.1*g.span*settings.slim*scale*(1-eye)*
        band(.05,.58,Math.hypot(x-g.jaw[j],y-g.jaw[j+1])/g.span);
      let tx=(dx-s*r*.28)*head+(dx+s*.3*v*r)*face-ex*.36*settings.eyes*scale*eye+c*jaw;
      let ty=(dy+c*r*.28)*head+(dy-c*.3*v*r)*face-ey*.36*settings.eyes*scale*eye+s*jaw;
      for (let b=0;b<brushes.length;b+=4) {
        const a=x-brushes[b], d=y-brushes[b+1];
        const weight=band(0,brushes[b+2],Math.hypot(a,d));
        tx+=(pushes[b/2]+a*brushes[b+3])*weight;
        ty+=(pushes[b/2+1]+d*brushes[b+3])*weight;
      }
      const edge=ramp(0,.065,Math.min(x/w,y/h,1-x/w,1-y/h));
      const nx=sx-limit(tx/w)*edge*w, ny=sy-limit(ty/h)*edge*h;
      const delta=Math.abs(nx-x)+Math.abs(ny-y);
      x=nx; y=ny;
      if (delta<.02) break;
    }
    result[i]=x/w;
    result[i+1]=y/h;
  }
  return result;
}

// Use a separate, reusable layer. Line work changes at landmark cadence, not
// at video cadence, and is never uploaded as an RGBA texture for each frame.
export function createMesh(canvas) {
  let layer, ctx, last, style, lastEdges, segments;
  function hide() {
    if (layer && !layer.hidden) { layer.hidden=true; layer.style.visibility="hidden"; }
    last=null;
  }
  function render(faces, edges, settings, size, marker) {
    if ((!settings.grid && !marker) || !faces.length || !edges) return hide();
    if (!layer) {
      layer=document.createElement("canvas");
      layer.dataset.pottrace="mesh";
      layer.style.cssText=canvas.style.cssText;
      layer.style.pointerEvents="none";
      layer.setAttribute("aria-hidden","true");
      canvas.after(layer);
      ctx=layer.getContext("2d");
    }
    const key=[settings.color,settings.opacity,settings.bold,settings.grid,settings.target,
      settings.size,marker?.index,marker?.region?.letter,...faces.map(f=>f.letter)].join("/");
    if (last===faces && key===style) return;
    last=faces;
    style=key;
    layer.hidden=false;
    layer.style.visibility=canvas.style.visibility;
    if (edges!==lastEdges) {
      const seen=new Set();
      segments=[];
      for(let i=0;i<edges.length;i+=2) {
        const a=edges[i],b=edges[i+1],key=Math.min(a,b)*512+Math.max(a,b);
        if(!seen.has(key)) segments.push(2*a,2*b);
        seen.add(key);
      }
      lastEdges=edges;
    }
    const w=size.width*3,h=size.height*3;
    if(layer.width!==w || layer.height!==h) {
      layer.width=w; layer.height=h;
    }
    ctx.clearRect(0,0,w,h);
    ctx.lineJoin="round";
    ctx.lineWidth=settings.bold ? 2 : 1;
    for(const region of faces) {
      const p=region.display;
      const span=region.geometry.span*3;
      if(settings.grid) {
        ctx.beginPath();
        for(let i=0;i<segments.length;i+=2) {
          const a=segments[i],b=segments[i+1];
          ctx.moveTo(p[a]*w,p[a+1]*h);
          ctx.lineTo(p[b]*w,p[b+1]*h);
        }
        ctx.globalAlpha=settings.opacity/100*Math.min(1,Math.max(.32,span/130));
        ctx.strokeStyle=settings.color;
        ctx.stroke();
        ctx.globalAlpha=1;
        if(region.letter) {
          const x=p[20]*w, y=Math.max(34,p[21]*h-14);
          ctx.fillStyle=region.letter===settings.target ? "#ffcf70" : "#74eaff";
          ctx.font="bold 32px system-ui";
          ctx.textAlign="center";
          ctx.strokeStyle="#152330";
          ctx.lineWidth=4;
          ctx.strokeText(region.letter,x,y);
          ctx.fillText(region.letter,x,y);
          ctx.lineWidth=settings.bold ? 2 : 1;
        }
      }
      if(marker?.region===region) {
        const x=p[2*marker.index]*w,y=p[2*marker.index+1]*h;
        ctx.strokeStyle=ctx.fillStyle="#ffcf70";
        ctx.beginPath();ctx.arc(x,y,5,0,2*Math.PI);ctx.fill();
        ctx.beginPath();ctx.arc(x,y,span*settings.size/100,0,2*Math.PI);ctx.stroke();
      }
    }
  }
  return { render,hide,dispose(){layer?.remove();} };
}
