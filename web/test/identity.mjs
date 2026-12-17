import assert from "node:assert/strict";
import test from "node:test";
import { readFile } from "node:fs/promises";
import { browserName, launch, state, toggle, panel } from "./browser.mjs";
import { installBeauty, asset, portrait, otherPortrait } from "./assets.mjs";

test(browserName+" | SFace cross-cut binding, reacquisition, mixed frame and cleanup",async t=>{
  const browser=await launch();
  t.after(()=>browser.close());
  const page=await browser.newPage();
  page.setDefaultTimeout(10000);
  const fixture=await readFile(new URL("fixture.html",import.meta.url));
  const url="https://www.bilibili.com/video/av170001/";
  await page.route("**/*",r=>r.request().url()===url?r.fulfill({contentType:"text/html",body:fixture}):r.abort());
  page.on("pageerror",e=>t.diagnostic(e.message));
  page.on("console",m=>{ if (m.type()==="error" && !m.text().includes("[W:onnxruntime")) t.diagnostic(m.text().slice(0,210)); });
  await page.goto(url);
  await page.mouse.click(5,5);
  await page.evaluate(async ([a,b])=>{
    await window.record(a,{other:b});
    document.querySelector("video").pause();
  },[await asset(portrait),await asset(otherPortrait)]);
  await installBeauty(page,true,true,true);
  await toggle(page);
  await state(page,"active");
  const info=page.locator(panel+" [data-person]");
  const mesh=page.locator("canvas[data-pottrace=mesh]");
  async function expectLabel(label) {
    try {
      await info.filter({hasText:label}).waitFor();
    } finally {
      t.diagnostic(await info.textContent()+" / "+await page.locator(panel+" [role=status]").textContent());
    }
    await state(page,"active");
  }
  const seek=time=>page.evaluate(t=>new Promise(done=>{
    const v=document.querySelector("video");
    v.addEventListener("seeked",done,{once:true});
    v.currentTime=t;
  }),time);
  await page.getByLabel("同一人物精修同步").check();
  await page.getByLabel("显示面部网格").check();
  await expectLabel("当前画面 A");
  await mesh.waitFor({state:"visible"});
  const visibleLines=await mesh.evaluate(canvas=>{
    const ctx=canvas.getContext("2d");
    return ctx.getImageData(0,0,canvas.width,canvas.height).data.filter((x,i)=>i%4===3 && x>32).length;
  });
  assert.ok(visibleLines>1000);
  await page.getByRole("button",{name:"精修",exact:true}).click();
  await page.getByLabel("在画面上精修").check();
  await page.mouse.move(272,238);
  await page.mouse.down();await page.mouse.move(290,245);await page.mouse.up();
  await expectLabel("精修目标 A");
  await page.getByLabel("在画面上精修").uncheck();
  await page.getByLabel("显示面部网格").uncheck();
  await mesh.waitFor({state:"hidden"});
  async function applied(){
    // A paused draw with identical slider values isolates the edit displacement.
    return page.evaluate(()=>{
      const root=document.querySelector("[data-pottrace=panel]").shadowRoot;
      const input=root.querySelector("input[type=color]");
      const gl=document.querySelector("canvas[data-pottrace=frame]").getContext("webgl2");
      input.dispatchEvent(new Event("input"));
      return gl.getUniform(gl.getParameter(gl.CURRENT_PROGRAM),
        gl.getUniformLocation(gl.getParameter(gl.CURRENT_PROGRAM),"edits"));
    });
  }
  assert.equal(await applied(),1);
  await seek(.8);
  await expectLabel("当前画面 B · 精修目标 A");
  assert.equal(await applied(),0);
  await seek(1.28);
  await expectLabel("当前画面 A · 精修目标 A");
  assert.equal(await applied(),1);
  await seek(1.86);
  await expectLabel(/当前画面 (A、B|B、A) · 精修目标 A/);
  assert.equal(await applied(),1);
  await seek(.1);
  await expectLabel("当前画面 A · 精修目标 A");
  // Observe every label change instead of polling at intervals longer than a cut.
  const transitions = await page.evaluate(async ()=>{
    const v=document.querySelector("video");
    const label=document.querySelector("[data-pottrace=panel]").shadowRoot.querySelector("[data-person]");
    const observed=[];
    await new Promise((done,reject)=>{
      const timer=setTimeout(()=>{observer.disconnect();reject(Error("No verified return: "+observed));},6500);
      const observer=new MutationObserver(()=>{
        const text=label.textContent;
        if (text==="当前画面 B · 精修目标 A") observed.push("B");
        if (observed.length && text==="当前画面 A · 精修目标 A") {
          observed.push("A");
          observer.disconnect();
          clearTimeout(timer);
          v.pause();
          done();
        }
      });
      observer.observe(label,{childList:true});
      v.loop=false;
      v.play().catch(reject);
    });
    return observed;
  });
  assert.equal(transitions[0],"B");
  assert.equal(transitions.at(-1),"A");
  await expectLabel(/当前画面 (A|B、A|A、B) · 精修目标 A/);
  assert.equal(await applied(),1);
  await page.getByRole("button",{name:"清空"}).click();
  await expectLabel("首次精修绑定人物");
  assert.equal(await applied(),0);
  await page.getByLabel("同一人物精修同步").uncheck();
  await info.waitFor({state:"hidden"});
  await page.waitForFunction(()=>!document.querySelector("[data-pottrace=mesh]") ||
    document.querySelector("[data-pottrace=mesh]").hidden);
  await page.evaluate(()=>{window.testResources.sface="data:,corrupt";});
  await page.getByLabel("同一人物精修同步").check();
  await info.filter({hasText:"人物模型不可用"}).waitFor();
  await state(page,"active");
  await toggle(page);
  assert.equal(await page.locator("[data-pottrace]").count(),0);
});
