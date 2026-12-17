import { createRenderer } from "./renderer.js";
import { analysisSize, createTracker } from "./face-tracker.js";
import { makeMask } from "./skin-mask.js";
import { faceGeometry, poseGeometry } from "./geometry.js";
import { correct, createEditor, decorate } from "./retouch.js";
import { createMesh, displayPoints } from "./mesh.js";
import fragment from "./beauty.frag";
export { customize } from "./studio.js";

export const title = "网页美颜";
const zero = [0,0,0,0];
const fullFrame = [0,0,1,1];

function setup(gl, program, texture) {
  const u = Object.fromEntries(["size","head","eyes","jaw","shape","trunk","torso","legs","limb",
    "beauty","body","radius","edits","brushes","pushes","bounds"].map(name => [name,gl.getUniformLocation(program,name)]));
  gl.pixelStorei(gl.UNPACK_ALIGNMENT,1);
  for (const [name,index] of [["mask",1],["person",2]]) {
    gl.uniform1i(gl.getUniformLocation(program,name),index);
    texture(gl.TEXTURE0+index);
    gl.texImage2D(gl.TEXTURE_2D,0,gl.RGBA,1,1,0,gl.RGBA,gl.UNSIGNED_BYTE,null);
  }
  let lastFace, lastPose;
  function upload(unit, image) {
    gl.activeTexture(unit);
    gl.texImage2D(gl.TEXTURE_2D,0,gl.RGBA,gl.RGBA,gl.UNSIGNED_BYTE,image);
  }
  return ({ region, pose, size, settings:s }) => {
    const face = region?.geometry;
    if (region !== lastFace) {
      if (region) {
        upload(gl.TEXTURE1,region.mask);
        if (region.brushes.length) {
          gl.uniform4fv(u.brushes,region.brushes);
          gl.uniform2fv(u.pushes,region.pushes);
        }
      }
      lastFace = region;
    }
    if (pose !== lastPose) {
      if (pose) {
        gl.activeTexture(gl.TEXTURE2);
        gl.texImage2D(gl.TEXTURE_2D,0,gl.R8,pose.width,pose.height,0,gl.RED,gl.UNSIGNED_BYTE,pose.alpha);
        gl.uniform4fv(u.limb,pose.limbs);
      }
      lastPose = pose;
    }
    gl.uniform2f(u.size,size.width,size.height);
    gl.uniform1f(u.radius,s.basic ? -1.5 : region?.radius ?? 0);
    gl.uniform1i(u.edits,(region?.brushes.length ?? 0)/4);
    gl.uniform4fv(u.eyes,face?.eyes ?? zero);
    gl.uniform4fv(u.jaw,face?.jaw ?? zero);
    gl.uniform4fv(u.head,face?.head ?? pose?.head ?? zero);
    const warp = (face?.confidence ?? 0)/100;
    gl.uniform4fv(u.shape,s.basic ? zero : [s.slim*warp,s.eyes*warp,s.smallFace*warp,s.smallHead/100]);
    gl.uniform3f(u.beauty,s.smooth/100,s.lift/100,s.tone/50);
    gl.uniform2f(u.body,(s.bodySmooth ?? 0)/100,(s.white ?? 0)/100);
    gl.uniform4fv(u.trunk,pose ? [...pose.shoulder,...pose.down] : zero);
    gl.uniform4fv(u.torso,pose ? [pose.breadth,pose.torso,pose.hipWidth,pose.reach] : zero);
    gl.uniform4fv(u.legs,pose ? [s.waist/100,pose.legs ? s.thinLeg/100 : 0,s.legLength/100,0] : zero);
    let bounds=fullFrame;
    if (!pose && face && !region.brushes.length) {
      const [x,y,r]=face.head;
      const margin=r*(s.smallHead ? 3.3 : 2.25);
      bounds=[(x-margin)/size.width,(y-margin)/size.height,(x+margin)/size.width,(y+margin)/size.height];
    }
    gl.uniform4fv(u.bounds,bounds);
  };
}

export function createEffect(canvas, video, refresh, fail) {
  const renderer = createRenderer(canvas,fragment,setup,true);
  let tracker;
  const editor = createEditor(canvas);
  const mesh = createMesh(canvas);
  let faces = [], maskCanvas, marker;
  let bodyTracker, poseError = false;
  let previous, region, lastStyle, lastPose, pose;

  function faceResult(frame, size, s) {
    const samples=frame?.faces ?? [];
    const letters=frame?.letters ?? samples.map(()=>null);
    s.report(tracker?.identification,letters);
    const selected = s.target ? letters.indexOf(s.target) : -1;
    const points = samples[Math.max(0,selected)];
    const style = JSON.stringify([s.grid,s.editing,s.slim,s.eyes,s.smallFace,s.smallHead,s.target,letters,s.edits]);
    if (previous === points && lastStyle === style) return;
    if (!s.sync && previous && points && s.edits.length) {
      const move = Math.hypot((points[2]-previous[2])*size.width,(points[3]-previous[3])*size.height);
      if (move > region.geometry.span*.65) s.clear();
    }
    faces=[];
    region=null;
    marker=null;
    const apply = !s.sync || (selected>=0 && letters.every(Boolean));
    const options = apply ? s : { ...s, edits:[] };
    for (const sample of samples) {
      const primary = sample === points;
      const corrected = primary ? correct(sample,size,options.edits) : sample;
      const geometry=faceGeometry(corrected,size);
      if (!(geometry.span>=6 && Number.isFinite(geometry.span))) continue;
      const letter=letters[samples.indexOf(sample)];
      if (primary) {
        const mask=makeMask(corrected,video,maskCanvas);
        if (!mask) continue;
        maskCanvas=mask.mask;
        region=decorate(mask,corrected,geometry,size,options);
        if (apply && selected>=0 && s.edits.length) region.check=frame.checks?.[selected];
        region.letter=letter;
        if (s.grid || s.editing) region.display=displayPoints(region,size,s);
        faces.unshift(region);
      } else {
        faces.push({ points:sample, display:sample, geometry, letter });
      }
    }
    if (!region && !s.sync && s.edits.length) s.clear();
    lastStyle = style;
    previous = region ? points : undefined;
  }

  function bodyResult(mediaTime, size, needed, level) {
    if (!needed || poseError) { lastPose = pose = null; return; }
    bodyTracker ??= createTracker(video,refresh,() => {
      poseError = true;
      bodyTracker.dispose();
      refresh();
    },true);
    const sample = bodyTracker.sample(mediaTime,level);
    if (sample !== lastPose) {
      const geometry = sample && poseGeometry(sample.joints,size);
      pose = geometry && { ...sample, ...geometry };
      lastPose = sample;
    }
  }

  return {
    render(mediaTime, s, level=0) {
      const size = analysisSize(video);
      if (s.basic) {
        mesh.hide();
        tracker?.dispose();
        bodyTracker?.dispose();
        tracker = bodyTracker = undefined;
        previous = region = lastPose = pose = null;
        poseError = false;
        editor(null);
        renderer.draw(video,{ size, settings:s, level });
        return ["active","已启用 · 基础美颜"];
      }
      if (s.needFace || s.smallHead) tracker ??= createTracker(video,refresh,fail);
      tracker?.configure(s.sync,s.grid || s.sync,s.report);
      const points = s.needFace || s.smallHead ? tracker.sample(mediaTime,level) : null;
      faceResult(points && tracker.visible,size,s);
      const mark = hit => {
        marker=hit;
        mesh.render(faces,tracker?.edges,s,size,marker);
      };
      editor(s.sync ? faces : faces.slice(0,1),size,s,mark);
      mark(s.editing ? marker : null);
      const needPose = !!(s.waist || s.thinLeg || s.legLength || s.bodySmooth || s.white || (s.smallHead && !region));
      bodyResult(mediaTime,size,needPose,level);
      const faceActive = region && s.needFace;
      const headActive = s.smallHead && (region || pose?.head);
      const bodyActive = headActive || (pose && ((s.waist && pose.torso) || (s.legLength && pose.reach)
        || (s.thinLeg && pose.legs) || s.bodySmooth || s.white));
      const loading = points === undefined || (needPose && !poseError && lastPose === undefined);
      const missing = (s.thinLeg && !pose?.legs) || (s.legLength && !pose?.reach) ||
        (s.waist && !pose?.torso) || (s.smallHead && !headActive);
      let notice = "";
      if (needPose && poseError) notice = "美体模型不可用";
      else if (loading) notice = "正在加载模型";
      else if (needPose && !pose) notice = "等待清晰的单人姿态";
      else if (missing) notice = "部分身体定位不清，已跳过";
      else if (s.needFace && !region) notice = "未定位到清晰人脸";
      if (!faceActive && !bodyActive) {
        return [loading ? "loading" : "waiting",notice + "，保持原画"];
      }
      renderer.draw(video,{ region, pose, size, settings:s, level });
      const active = faceActive && bodyActive ? "美颜与美体" : faceActive ? "单脸美颜" : "美体";
      return ["active","已启用 · " + active + (notice ? " · " + notice : "")];
    },
    suspend(comparing) {
      if (!comparing) tracker?.configure(false,false);
      editor(null);
      mesh.hide();
    },
    reset(replaced) {
      if (replaced) tracker?.configure(false,false);
      tracker?.reset();
      bodyTracker?.reset();
      editor(null);
      mesh.hide();
      faces=[];
      marker=null;
      previous = region = lastPose = pose = null;
    },
    dispose() {
      tracker?.dispose();
      bodyTracker?.dispose();
      mesh.dispose();
      renderer.dispose();
    }
  };
}
