const css = `
  :host { all: initial; position: fixed; right: 18px; top: 76px; z-index: 2147483647; color-scheme: dark; }
  section { box-sizing: border-box; width: min(260px, 95vw); padding: 16px; border-radius: 14px;
    color: #f5f7fb; background: #17202bf5; border: 1px solid #ffffff21; box-shadow: 0 8px 32px #0004;
    font: 14px/1.5 system-ui, "Microsoft YaHei", sans-serif; }
  header, label, div { display: flex; align-items: center; gap: 6px; }
  header, div { justify-content: space-between; }
  button { color: inherit; font: inherit; border: 0; border-radius: 8px; padding: 4px 8px; background: #ffffff14; cursor: pointer; }
  button:hover, button:focus-visible { background: #ffffff26; }
  .compare { width: 100%; padding: 8px; margin-top: 12px; touch-action: none; user-select: none; }
  button:active { color: #70e9d3; }
  p { margin: 6px 0 14px; color: #88e5d7; font-size: 13px; }
  p[data-state="error"] { color: #ffc9a8; }
  input { accent-color: #59d6c2; margin: 0; }
  input[type="range"] { display: block; width: 100%; margin: 6px 0 12px; }
  output { color: #c2ceda; font-variant-numeric: tabular-nums; }
`;

export function createPanel(mode, update, close) {
  const host = document.createElement("div");
  host.dataset.pottrace = "panel";
  const shadow = host.attachShadow({ mode: "open" });

  function add(parent, tag, text = "") {
    const node = document.createElement(tag);
    node.textContent = text;
    parent.append(node);
    return node;
  }

  add(shadow, "style", css);
  const section = add(shadow, "section");
  const header = add(section, "header");
  add(header, "strong", "PotTrace · " + mode.title);
  add(header, "button", "关闭").onclick = close;
  const message = add(section, "p");
  message.setAttribute("role", "status");
  const values = {};
  for (const [id, name, value] of mode.controls) {
    const row = add(section, "div");
    const label = add(row, "label");
    values[id] = value;
    if (typeof value === "boolean") {
      const input = add(label, "input");
      input.type = "checkbox";
      label.append(name);
      input.onchange = () => {
        values[id] = input.checked;
        update();
      };
    } else {
      label.textContent = name;
      label.htmlFor = id;
      const output = add(row, "output", value + "%");
      const slider = add(section, "input");
      Object.assign(slider, { type: "range", id, min: "0", max: "100", value });
      slider.oninput = () => {
        output.value = slider.value + "%";
        values[id] = slider.valueAsNumber;
        update();
      };
    }
  }
  const compare = add(section, "button", "按住看原画");
  compare.className = "compare";

  let holding = false;
  function hold(active) {
    if (holding === active) return;
    holding = active;
    update();
  }
  compare.onpointerdown = event => {
    if (event.button !== 0) return;
    compare.setPointerCapture(event.pointerId);
    hold(true);
  };
  const release = () => hold(false);
  compare.onpointerup = compare.onpointercancel = compare.onlostpointercapture = compare.onblur = release;
  compare.onkeydown = compare.onkeyup = event => {
    if (event.key !== " " && event.key !== "Enter") return;
    event.preventDefault();
    hold(event.type === "keydown");
  };
  section.onkeydown = section.onkeyup = event => event.stopPropagation();
  window.addEventListener("blur", release);

  return {
    get settings() {
      return holding || !Object.values(values).some(Boolean) ? null : values;
    },
    status(state, text) {
      if (message.dataset.state === state && message.textContent === text) return;
      message.dataset.state = state;
      message.textContent = text;
    },
    mount(root) {
      if (host.parentElement !== root) root.append(host);
    },
    dispose() {
      window.removeEventListener("blur", release);
      host.remove();
    }
  };
}
