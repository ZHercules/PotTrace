"""Navigate the Studio panel using its stable UI Automation IDs."""


def select_tool(window, name):
    if name in ("ShortcutEditor", "Prerender", "KeyHint"):
        path = ("SettingsPage",)
    elif name in ("Precise", "Mesh"):
        path = ("BeautyPage",)
    elif name in ("Lift", "Smooth", "Tone", "SceneFill", "SceneTemperature", "SceneDiffusion",
                  "CoolPortrait", "WarmPortrait", "StudioPortrait"):
        path = ("BeautyPage", "SkinTab")
    elif name in ("SmallFace", "Slim", "Jaw", "Narrow"):
        path = ("BeautyPage", "ShapeTab")
    elif name == "Eyes":
        path = ("BeautyPage", "FeaturesTab")
    elif name in ("EditMode", "PersonSync"):
        path = ("BeautyPage", "RetouchTab")
    elif name in ("SmallHead", "Waist", "ThinLeg", "ThinArm", "LegLength"):
        path = ("BodyGroup", "FigureTab")
    elif name in ("BodySmooth", "BodyWhite"):
        path = ("BodyGroup", "BodySkinTab")
    else:
        return
    for tab in path:
        selector = window.child_window(auto_id=tab, control_type="RadioButton").wrapper_object().iface_selection_item
        if not selector.CurrentIsSelected:
            selector.Select()
