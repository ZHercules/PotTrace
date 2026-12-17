const face = [
  ["smooth", "磨皮", 65], ["lift", "肤色提亮", 38], ["tone", "肤色冷暖", 0, -50, 50],
  ["slim", "瘦脸", 0], ["eyes", "大眼", 0], ["smallFace", "小脸", 0]
];
const body = [
  ["smallHead", "小头", 0], ["waist", "瘦身", 0], ["thinLeg", "瘦腿", 0],
  ["legLength", "长腿", 0], ["bodySmooth", "身体磨皮", 0], ["white", "身体美白", 0]
];
const presets = { 自然:[20,8,0], 清透:[12,18,3], 柔和:[35,10,5], 加强:[90,60,2] };

export function customize({ section, control, values, add, update }) {
  const button = (parent, text, action) => {
    const el = add(parent, "button", text);
    el.onclick = action;
    return el;
  };
  const tabs = add(section, "nav");
  const options = add(section,"div");
  const display = add(section,"div");
  const quality = add(display,"select");
  quality.setAttribute("aria-label","播放画质");
  for (const [value,text] of [["auto","自动"],["fast","流畅"],["detail","高清"]]) {
    add(quality,"option",text).value=value;
  }
  quality.onchange=update;
  const stats=add(display,"small","播放时显示特效帧率");
  stats.dataset.performance="";
  stats.title="每秒提交美颜画面的次数、浏览器报告的掉帧比例和美颜输出尺寸";
  const identity = add(section,"small");
  identity.hidden = true;
  identity.dataset.person = "";
  let target = null;
  const pages = ["美颜","美体","精修"].map((label, index) => {
    const tab = button(tabs, label, () => select(index));
    return { tab, view: add(section, "article") };
  });
  function select(index) {
    pages.forEach(({tab,view}, i) => {
      tab.setAttribute("aria-pressed", i === index);
      view.hidden = i !== index;
    });
    if (index !== 2 && edit.checked) { edit.checked = false; update(); }
  }
  const precise = check("精准面部",pages[0].view);
  precise.checked = true;
  const hint = add(pages[0].view,"small","基础模式按肤色处理整幅画面，可能影响相近颜色的背景。");
  hint.hidden = true;
  const looks = add(pages[0].view,"nav");
  const setters = {};
  function apply(list, preset = list.map(() => 0)) {
    preset.forEach((v,i) => setters[list[i][0]](v));
    update();
  }
  for (const [name,preset] of Object.entries(presets)) button(looks,name,() => apply(face,preset));
  for (const [i,list] of [face,body].entries()) {
    const parent = pages[i].view;
    for (const spec of list) setters[spec[0]] = control(parent,spec);
    button(parent, i ? "美体归零" : "美颜归零", () => apply(list));
  }
  const tools = pages[2].view;
  function check(name,parent = tools) {
    const label = add(parent,"label");
    const input = add(label,"input");
    input.type = "checkbox";
    input.onchange = update;
    label.append(name);
    return input;
  }
  const grid = check("显示面部网格",options);
  const person = check("同一人物精修同步",options);
  person.parentElement.title="首次使用按需加载约 49 MB。本片内匹配，关闭或换片即清除。";
  const edit = check("在画面上精修");
  person.onchange = () => {
    clear();
    identity.hidden=!person.checked;
    identity.textContent="正在加载人物模型 · 首次约 49 MB";
    update();
  };
  precise.onchange = () => {
    hint.hidden = precise.checked;
    options.hidden = !precise.checked;
    pages[1].tab.disabled = pages[2].tab.disabled = !precise.checked;
    for (const [id] of face.slice(3)) section.querySelector("#"+id).disabled = !precise.checked;
    if (!precise.checked) {
      edit.checked = grid.checked = person.checked = false;
      identity.hidden = true;
      clear();
    }
    update();
  };
  edit.onchange = () => { if (edit.checked) grid.checked = true; update(); };
  const row = add(tools,"div");
  const tool = add(row,"select");
  tool.setAttribute("aria-label","精修工具");
  for (const [id,name] of Object.entries({
    push:"推移塑形", grow:"局部放大", shrink:"局部收缩", correct:"校正定位", protect:"保护肤质", restore:"恢复肤质处理"
  })) add(tool,"option",name).value = id;
  const color = add(row,"input");
  color.type = "color";
  color.value = "#75e2ff";
  color.setAttribute("aria-label","网格颜色");
  color.oninput = tool.onchange = update;
  control(tools,["size","精修范围",45,10,100]);
  control(tools,["power","精修力度",50,1,100]);
  control(tools,["opacity","网格透明度",65,10,100]);
  const bold = check("加粗网格");
  const bar = add(tools,"nav");
  const edits = [], future = [];
  function sync() {
    undo.disabled = !edits.length;
    redo.disabled = !future.length;
    reset.disabled = !edits.length && !future.length;
  }
  function clear() { target=null; edits.length = future.length = 0; sync(); }
  function report(state,letters) {
    if (!person.checked) return;
    const names=letters.map(name=>name || "待确认").join("、") || "无人脸";
    const text = state === "error" ? "人物模型不可用，取消同步可继续普通精修" :
      typeof state === "number" ? (state===100 ? "正在校验并初始化人物模型" : "正在加载人物模型 · "+state+"% / 约 49 MB") :
      state !== "ready" ? "正在加载人物模型 · 首次约 49 MB" :
      "当前画面 " + names + " · " + (target ? "精修目标 " + target : "首次精修绑定人物");
    if (identity.textContent!==text) identity.textContent=text;
  }
  function move(source, target) {
    if (source.length) { target.push(source.pop()); sync(); update(); }
  }
  const undo = button(bar,"撤销",() => move(edits, future));
  const redo = button(bar,"重做",() => move(future, edits));
  const reset = button(bar,"清空",() => { clear(); update(); });
  tools.addEventListener("keydown", e => {
    if (!e.ctrlKey || !["z","y"].includes(e.key.toLowerCase())) return;
    e.preventDefault();
    (e.key.toLowerCase() === "z" ? undo : redo).click();
  });
  function commit(stroke,letter) {
    if (person.checked) {
      if (!letter || (target && letter!==target)) {
        identity.textContent = target ? "已绑定 " + target + "，请先清空再换人" : "等待清晰正脸并确认编号后再精修";
        return;
      }
      target=letter;
    }
    if (edits.length === 24) edits.shift();
    edits.push(stroke);
    future.length = 0;
    sync();
    update();
  }
  add(tools,"small","建议暂停后点按或拖动。最多 24 步。同步只在本片生效，换人前请清空。");
  select(0);
  sync();
  return {
    stats(sample,w,h) {
      stats.textContent=sample ? (sample.fps>0 ? "特效 "+Math.round(sample.fps)+" fps · "+w+"×"+h : "原画")+
        " · 掉帧 "+sample.drop.toFixed(1)+"%" : "播放时显示特效帧率";
    },
    clear(keepTarget) { if (!keepTarget || !person.checked) clear(); },
    settings() {
      if (!precise.checked) {
        const { smooth, lift, tone } = values;
        return smooth || lift || tone ? { basic:true, smooth, lift, tone, quality:quality.value } : null;
      }
      const needFace = face.some(([key]) => values[key]) || grid.checked || edit.checked || person.checked || edits.length > 0;
      const needBody = body.some(([key]) => values[key]);
      if (!needFace && !needBody) return null;
      return { ...values, needFace, needBody, quality:quality.value, grid:grid.checked, editing:edit.checked, tool:tool.value,
        color:color.value, bold:bold.checked, edits, commit, clear, sync:person.checked, target, report };
    }
  };
}
