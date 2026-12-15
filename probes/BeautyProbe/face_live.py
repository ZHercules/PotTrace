"""Manual, visible EVR verification. No captured image is saved."""
import argparse
import ctypes
import json
import mmap
import os
import sqlite3
import struct
import subprocess
import sys
import time
from pathlib import Path

from face_fixture import OUT, ROOT, RUNTIME, digest, require
sys.path.insert(0, str(ROOT/"probes/DirectShowProbe"))
from run_collector_probe import send, psutil, windows, imageio_ffmpeg, guard
import win32gui as gui
import win32process
from PIL import ImageGrab, ImageChops, ImageStat
from pywinauto import Application


def fixture(clip, fps, distant=False, sideways=False, person=False, body=False):
    require(digest((ROOT/".tools/beauty-runtime/astronaut.png").read_bytes()) == PORTRAIT, "fixture mismatch")
    portrait=("[0:v]crop=384:216:'32+if(between(t,10,14),14*sin(PI*(t-10)),0)':12,"
              "scale=1280:720:flags=bicubic[f];")
    if distant:
        # About 13 pixels between the eyes in the 384-wide analysis surface.
        # Sweep from the centre to both edges of the initial search window.
        portrait=(f"color=c=gray:s=1280x720:r={fps}[bg];"
                  "[bg][0:v]overlay='416+if(between(t,10,14),310*sin(PI*(t-10)/2),0)':160[f];")
    if sideways:
        # Roll the public fixture 90 degrees and pan it across a fixed viewport.
        # The visible jaw now travels on the left of the face.
        portrait=("[0:v]transpose=clock,scale=768:768,pad=896:768:0:0,"
                  "crop=384:216:'402+if(between(t,10,14),14*sin(PI*(t-10)),0)':230,"
                  "scale=1280:720:flags=bicubic[f];")
    extra=[]
    source=ROOT/".tools/beauty-runtime/astronaut.png"
    if body:
        from models import FILES
        source=source.with_name("pose.jpg")
        require(digest(source.read_bytes())==FILES["https://storage.googleapis.com/mediapipe-assets/pose.jpg"],
                "body fixture mismatch")
        portrait=("[0:v]scale=-2:720,pad=1440:720:(ow-iw)/2:0,"
                  "crop=1280:720:'80+if(between(t,10,14),70*sin(PI*(t-10)),0)':0[f];")
    switch="[f]drawbox=c=gray:t=fill:enable='between(t,15,17)'[cut];"
    if person:
        from models import PERSON
        second=ROOT/".tools/beauty-runtime/grace_hopper.jpg"
        require(digest(second.read_bytes())==PERSON[second.name][1],"second fixture mismatch")
        extra=["-loop","1","-framerate",str(fps),"-i",str(second)]
        switch=("[2:v]scale=854:1000,pad=1280:1000:213:0,crop=1280:720:0:0,split[g][right];"
                "[f]split[one][left];[left]crop=640:720:320:0[a];[right]crop=640:720:320:0[b];"
                "[a][b]hstack[pair];[one][g]overlay=enable='between(t,15,17)'[different];"
                "[different]drawbox=c=gray:t=fill:enable='between(t,17,18)'[back];"
                "[back][pair]overlay=enable='between(t,21,25)'[cut];")
    subprocess.run([imageio_ffmpeg.get_ffmpeg_exe(), "-v", "error", "-nostdin", "-n", "-loop", "1",
                    "-framerate", str(fps), "-i", str(source),
                    "-f", "lavfi", "-i", f"testsrc2=size=160x64:rate={fps}",
                    *extra,"-filter_complex", portrait+switch+
                    "[cut][1:v]overlay=0:650,format=yuv420p",
                    "-t", "40", "-preset", "veryfast",
                    "-crf", "12", "-color_primaries", "bt709", "-colorspace", "bt709", "-color_trc",
                    "bt709", str(clip)], check=True)


def block_fixture(clip, fps):
    # Five columns with constant Y, small alternating Cr steps and an
    # untouched neutral control. The three rows have 4, 8 and 16 px blocks.
    def columns(values, width):
        expr=str(values[-1])
        for i in reversed(range(len(values)-1)):
            expr=f"if(lt(X,{(i+1)*width}),{values[i]},{expr})"
        return expr
    y=columns([121,78,125,88,121],256)
    cb=columns([128,129,129,127,128],128)
    cr=columns([132,134,135,139,128],128)
    size="if(lt(Y,120),2,if(lt(Y,240),4,8))"
    delta=f"if(lt(X,512),4*mod(floor(X/{size})+floor(Y/{size}),2)-2,0)"
    source=(f"nullsrc=size=1280x720:rate={fps},format=yuv420p,trim=end_frame=1,"
            f"geq=lum='{y}':cb='{cb}':cr='{cr}+{delta}',loop=loop=-1:size=1")
    subprocess.run([imageio_ffmpeg.get_ffmpeg_exe(),"-v","error","-nostdin","-n",
                    "-f","lavfi","-i",source,"-f","lavfi","-i",f"testsrc2=size=160x64:rate={fps}",
                    "-filter_complex","[0:v][1:v]overlay=0:650,format=yuv420p","-t","24",
                    "-preset","veryfast","-crf","1","-color_primaries","bt709","-colorspace","bt709",
                    "-color_trc","bt709",str(clip)],check=True)


def block_stats(original, lifted):
    # Subtract before measuring spatial variance. YUV decoding and color
    # conversion can already give the original a small green-channel ripple.
    diff=ImageChops.subtract(lifted.getchannel("G"),original.getchannel("G"),offset=128)
    stats={}
    for col,name in enumerate(("wall","shadow","muted","skin","neutral")):
        samples=[]
        for row in range(3):
            left,top=col*256+48,row*240+60
            patch=ImageStat.Stat(diff.crop((left,top,left+160,top+96)))
            samples.append((round(patch.mean[0]-128,2),round(patch.stddev[0],2)))
        stats[name]=samples
    return stats


def until(f, seconds=8):
    end=time.perf_counter()+seconds
    while time.perf_counter() < end:
        value=f()
        if value:
            return value
        time.sleep(.01)
    raise RuntimeError("timeout at line "+str(f.__code__.co_firstlineno))


def run(folder, case, clip, pause_first=False, blocks=False, distant=False, retouch=False, sideways=False, person=False,
        change_movie=False, body=False):
    folder=folder.resolve(strict=True)
    case=case.resolve(strict=True)
    plugin=folder/"Extension/Playback/Statistics"
    exe=folder/"PotPlayerMini64.exe"
    record=json.loads((plugin/"pottrace-install.json").read_text(encoding="utf-8-sig"))
    studio=record.get("Product")=="Studio"
    panel_dir=Path(record["ActiveDirectory"]) if studio else case/"face-preview"
    require(panel_dir.resolve(strict=True).is_relative_to(case), "panel outside isolated test case")
    pane=panel_dir/"PotTrace.BeautyPreview.exe"
    db=case/"Data/pottrace.db"
    require(folder.parent.parent==OUT and case.parent==OUT and case.name.startswith("beauty-")
            and folder.parent.name.startswith("installed-collector-")
            and digest((folder/"PotPlayer64.dll").read_bytes()) ==
            "a8db6c0503449a5e83c3f053aa1e1671a23c06c33a1f36a5ec4e92cde6d23d12"
            and "[PotTraceFixture]" in exe.with_suffix(".ini").read_text(encoding="utf-16")
            and digest((plugin/"ReShade64.dll").read_bytes()) == RUNTIME
            and Path(record["DataRoot"])
            == case/"Data", "test fixture required")
    require(not any((p.info["name"] or "").lower() in ("potplayermini64.exe","potplayer64.exe",
                "pottrace.beautypreview.exe","pottrace.facehost.exe","pottrace.exe")
                for p in psutil.process_iter(["name"])), "close players and panels first")
    ini=exe.with_suffix(".ini")
    require(ini.resolve()==ini,"unexpected fixture INI redirect")
    saved_ini=ini.read_bytes()
    ctypes.windll.user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
    player=subprocess.Popen([str(exe),str(clip),"/new","/seek=0"], cwd=folder,
                            env=dict(os.environ, WEBVIEW2_USER_DATA_FOLDER=str(case/"webview")))
    pid=player.pid
    h=panel=mem=None
    owned_clips=[clip.name]

    def state():
        require(player.poll() is None and win32process.GetWindowThreadProcessId(h)[1]==pid and
                clip.name in gui.GetWindowText(h), "test clip changed")
        return send(h,0x400,0x5006),send(h,0x400,0x5004)

    def active():
        with sqlite3.connect(db.as_uri()+"?mode=ro",uri=True) as conn:
            entries=[json.loads(r[0]) for r in conn.execute(
                "select Payload from Session where json_extract(Payload,'$.EndedUtc') is null")]
        if len(entries)==1 and entries[0]["SourcePath"]==str(clip):
            return entries[0]

    def image():
        state()
        return ImageGrab.grab(bbox=box,all_screens=True)

    def difference(a,b):
        return round(sum(ImageStat.Stat(ImageChops.difference(a,b)).mean)/3,5)

    try:
        h=until(lambda:next((e["hwnd"] for e in windows(pid) if e["cls"]=="PotPlayer64"),None))
        until(lambda:clip.name in gui.GetWindowText(h) and state()[0]==2 and active())
        modules={Path(m.path) for m in psutil.Process(pid).memory_maps()}
        require(all(path in modules for path in (plugin/"PotTrace.Collector.ax",plugin/"PotTrace.Bridge.dll",
                plugin/"ReShade64.dll",folder/"PotTraceFace.addon64")), "test components missing")
        if pause_first:
            until(lambda:state()[1]>=6100)
            send(h,0x400,0x5007,1)
            until(lambda:state()[0]==1)
            # The status word can flip before the clock's final update.
            # Take the reference before requesting the panel or any effect.
            samples=[state()]
            for _ in range(12):
                time.sleep(.1)
                samples.append(state())
            paused_at=samples[-1]
            require(all(s[0]==1 for s in samples) and len(set(samples[-5:]))==1,
                    "pause clock did not settle before opening the panel")
            print("Pause transition before panel launch",samples[0],paused_at,flush=True)
        if studio:
            # The listener must have started through the actual packaged extension.
            import win32event
            event=win32event.OpenEvent(2,False,"Local\\PotTrace.Studio."+panel_dir.name)
            win32event.SetEvent(event)
            event.Close()
        else:
            os.startfile(str(folder/"PotTrace 美颜验证.lnk"))
        title="PotTrace Studio · 美颜与美体" if studio else "PotTrace · 美颜验证"
        panel=until(lambda:gui.FindWindow(None,title))
        require(Path(psutil.Process(win32process.GetWindowThreadProcessId(panel)[1]).exe())==pane,
                "wrong panel")
        window=Application(backend="uia").connect(handle=panel).window(handle=panel)
        def control(key):
            kind={"SwitchEffect":"Button","Original":"Button","Precise":"CheckBox",
                  "Mesh":"CheckBox","Feedback":"Text","EditMode":"CheckBox","PersonSync":"CheckBox",
                  "UndoEdit":"Button","RedoEdit":"Button","ResetEdit":"Button","ResetBody":"Button",
                  "BrushTool":"ComboBox","EditCount":"Text","EditHint":"Text","PersonLegend":"Text"}.get(key,"Slider")
            return window.child_window(auto_id=key,control_type=kind,found_index=0).wrapper_object()
        time.sleep(.35)
        button=control("SwitchEffect")
        if not blocks:
            control("Precise").toggle()
        keys=("Lift","Smooth") if blocks else ("Lift","Smooth","Slim","Eyes","SmallFace")
        if body:
            window.child_window(auto_id="BodyGroup").wrapper_object().expand()
            body_keys=("SmallHead","Waist","ThinLeg","LegLength","BodySmooth","BodyWhite")
            keys+=body_keys
        sliders={k:control(k).iface_range_value for k in keys}
        # A profile or very small face intentionally suppresses automatic shape.
        light_only=blocks or distant or sideways
        sliders["Lift"].SetValue(100 if light_only else 0)
        sliders["Smooth"].SetValue(0 if light_only or body else 100)
        if body:
            sliders["SmallHead"].SetValue(100)
        children=[]
        def add(child,_):
            if gui.IsWindowVisible(child) and gui.GetClassName(child).startswith("Afx:") and gui.GetClientRect(child)[2]>=160:
                children.append(child)
        gui.EnumChildWindows(h,add,None)
        surface=children[0]
        gui.SetWindowPos(h,-1,0,0,0,0,0x43)
        until(lambda:state()[1]>=5800)
        x,y=gui.ClientToScreen(surface,(0,0))
        _,_,w,t=gui.GetClientRect(surface)
        box=(x,y,x+w,y+t) if blocks else (x+w//3,y+t//5,x+w*2//3,y+t*4//5)
        if body:
            box=(x+w//5,y+t//8,x+4*w//5,y+t*93//100)
        print("Video surface",w,t,"panel ready",flush=True)
        base=image()
        results=[]
        until(lambda:button.is_enabled())
        if pause_first:
            require(paused_at==state(),f"opening the panel changed the paused position {paused_at} -> {state()}")
        if blocks:
            require((w,t)==(1280,720),"expected unscaled 720p test surface")
            def changed(on):
                shot=image()
                a,b=shot.getpixel((880,108))[1],base.getpixel((880,108))[1]
                if (a-b>10 if on else a==b):
                    return shot
            for smooth in (0,100):
                sliders["Smooth"].SetValue(smooth)
                start=time.perf_counter()
                button.invoke()
                lifted=until(lambda:changed(True),1)
                elapsed=round((time.perf_counter()-start)*1000,1)
                stats=block_stats(base,lifted)
                print("Lift 100, smooth",smooth,elapsed,stats,flush=True)
                require(elapsed<1000,"basic lift over one second")
                if not pause_first:
                    require(state()[0]==2,"playback stopped during basic lift")
                button.invoke()
                restored=until(lambda:changed(False),1)
                if pause_first:
                    # Exclude the player's transient shader status text. Check the
                    # static test fields, the independent frame stamp and clock.
                    diff=ImageChops.difference(base,restored)
                    print("Restored",paused_at,state(),"difference bounds",diff.getbbox(),flush=True)
                    require(paused_at==state() and diff.crop((0,650,160,714)).getbbox() is None and
                            diff.crop((40,100,1240,636)).getbbox() is None,"paused frame changed")
                require(all(sd<2 for column in stats.values() for _,sd in column) and
                        all(mean>14 for mean,_ in stats["skin"]) and
                        all(abs(mean)<.5 for mean,_ in stats["neutral"]),"uneven or missing basic lift")
                results.append(dict(smooth=smooth,response=elapsed,blocks=stats))
            return dict(samples=results)
        start=time.perf_counter()
        button.invoke()
        until(lambda:button.window_text()=="关闭美颜",2)
        created=ctypes.c_longlong()
        rest=(ctypes.c_longlong*3)()
        require(ctypes.windll.kernel32.GetProcessTimes(ctypes.c_void_p(int(player._handle)),ctypes.byref(created),
            ctypes.byref(rest,0),ctypes.byref(rest,8),ctypes.byref(rest,16)), "clock unavailable")
        name=f"Local\\PotTrace.Face5.{pid}.{created.value}"
        # Do not create a 128-byte mapping before the panel has allocated the channel.
        kernel=ctypes.windll.kernel32
        kernel.OpenFileMappingW.restype=ctypes.c_void_p
        reader=until(lambda:kernel.OpenFileMappingW(4,False,name),1)
        mem=mmap.mmap(-1,15800 if retouch or body else 128,tagname=name,access=mmap.ACCESS_READ)
        kernel.CloseHandle(ctypes.c_void_p(reader))

        def header():
            return struct.unpack_from("<18i",mem,40) if mem else ()

        def measure(label,expected,begin):
            def changed():
                value=difference(base,image())
                if (expected and value>.01) or (not expected and value<.007):
                    return (value,round((time.perf_counter()-begin)*1000,1))
            try:
                delta,elapsed=until(changed,1)
            except RuntimeError:
                print(label,header(),control("Feedback").window_text(),difference(base,image()),flush=True)
                raise
            require(elapsed<=1000, "response over 1 second")
            results.append([label,elapsed,delta])
            print(label,elapsed,delta,flush=True)

        if body:
            def pose_status(): return struct.unpack_from("<i",mem,15796)[0]
            def body_change(key,enabled,begin):
                def changed():
                    frame=image()
                    diff=ImageChops.difference(base,frame)
                    magnitude=sum(ImageStat.Stat(diff).mean)/3
                    count=sum(diff.convert("L").histogram()[2:])
                    if (enabled and count>65 and header()[0]==1) or (not enabled and magnitude<.001):
                        return (round((time.perf_counter()-begin)*1000,1),round(magnitude,5),count)
                try:
                    ms,delta,count=until(changed,1)
                except RuntimeError:
                    print("Body failure",key,header(),pose_status(),difference(base,image()),flush=True)
                    raise
                print(key,ms,delta,count,flush=True)
                results.append([key,ms,delta,count])
                require(ms<1000 and state()==paused_at,"body latency or paused position")
            for k in body_keys:
                if k!=body_keys[0]:
                    start=time.perf_counter()
                    sliders[k].SetValue(100)
                body_change(k,True,start)
                start=time.perf_counter()
                sliders[k].SetValue(0)
                body_change(k+"Off",False,start)
            for k in body_keys: sliders[k].SetValue(75)
            until(lambda:pose_status()==1 and header()[0]==1,1)
            send(h,0x400,0x5007,2)
            until(lambda:state()[0]==2 and state()[1]>=10000,6)
            start_counts=header()
            until(lambda:state()[1]>=13900,6)
            end_counts=header()
            rendered=end_counts[3]-start_counts[3]
            missed=end_counts[4]-start_counts[4]
            print("Body motion rendered",rendered,"late",missed,flush=True)
            require(rendered>=30 and missed<=max(3,rendered*.05),"body missed presentation budget")
            until(lambda:header()[0]==2 and pose_status()==2,4)
            until(lambda:header()[0]==1 and pose_status()==1,4)
            control("ResetBody").invoke()
            until(lambda:header()[0]==6 and all(sliders[k].CurrentValue==0 for k in body_keys),1)
            print("Empty frame, pose reacquisition and reset passed")
            return dict(values=results,rendered=rendered,late=missed)
        measure("firstPausedStart" if pause_first else "start",True,start)
        mesh=control("Mesh")
        require(mesh.get_toggle_state()==0,"mesh must default to off")
        if retouch:
            sliders["Smooth"].SetValue(0)
            measure("neutral",False,time.perf_counter())
            def word(offset):return struct.unpack_from("<i",mem,offset)[0]
            def acknowledged():
                return word(84)==word(128) and word(40)==1
            edit=control("EditMode")
            if person:
                sync=control("PersonSync")
                require(not sync.get_toggle_state() and sync.is_enabled(),"person sync must be optional")
                sync.toggle()
            edit.toggle()
            window.set_focus()
            until(lambda:acknowledged() and word(132)==(7 if person else 3) and word(748)==1,2)
            overlay=until(lambda:gui.FindWindow(None,"PotTrace · 网格交互"),2)
            require(win32process.GetWindowThreadProcessId(overlay)[1]==win32process.GetWindowThreadProcessId(panel)[1],
                    "overlay owner mismatch")
            until(lambda:gui.IsWindowVisible(overlay) and gui.GetClientRect(overlay)[2]>160,2)
            time.sleep(.25)
            if person:
                def badge(color):
                    state()
                    # The transparent edit layer has an alpha of 1/255.
                    # Check the actual 5x7 A above the face with rounding
                    # tolerance, not just the color of any grid fragment.
                    def point(i): return struct.unpack_from("<ff",mem,784+8*i)
                    size=max(2,min(5,round(t/360)))
                    cx=round((point(33)[0]+point(263)[0])*w/2)
                    top=max(2,round(min(point(i)[1] for i in range(468))*t-13*size))
                    left=round(cx-5.5*size)
                    shot=ImageGrab.grab(bbox=(x+left-3,y+top-3,x+left+11*size+3,y+top+11*size+3),all_screens=True)
                    def matches(dx,dy):
                        for row,bits in enumerate((14,17,17,31,17,17,17)):
                            for col in range(5):
                                pixel=shot.getpixel(((col+3)*size+dx,(row+2)*size+dy))
                                expected=(17,23,28) if bits&(16>>col) else color
                                if any(abs(a-b)>4 for a,b in zip(pixel,expected)): return False
                        return True
                    return any(matches(dx,dy) for dx in range(1,7) for dy in range(1,7))
                until(lambda:mem[15760]==ord("A") and word(15764)==0 and badge((128,229,244)),1)
                legend=control("PersonLegend")
                until(lambda:"当前画面  A" in legend.window_text(),1)
                print("Unbound A displayed on the panel and grid",flush=True)
            track=word(752)
            _,_,ow,oh=gui.GetClientRect(overlay)
            px,py=struct.unpack_from("<ff",mem,784+8) # nose tip
            cx,cy=round(px*ow),round(py*oh)
            print("Retouch surface",ow,oh,"destination",struct.unpack_from("<4i",mem,768),
                  "projected point in bounds",0<cx<ow and 0<cy<oh,flush=True)
            require(0<cx<ow and 0<cy<oh,"projected point outside window")
            start=time.perf_counter()
            import win32api
            original_pointer=win32api.GetCursorPos()
            def pointer(msg,dx,button):
                require(gui.IsWindowVisible(overlay) and state()==paused_at,"retouch target changed")
                pt=gui.ClientToScreen(overlay,(cx+dx,cy))
                win32api.SetCursorPos(pt)
                time.sleep(.025)
                if msg==0x201:
                    print("Hover target",gui.WindowFromPoint(pt)==overlay,"screen offset",
                          (pt[0]-x-cx,pt[1]-y-cy),flush=True)
                    require(gui.WindowFromPoint(pt)==overlay,"face did not receive pointer")
                gui.SendMessage(overlay,msg,button,((cy&65535)<<16)|((cx+dx)&65535))
            try:
                pointer(0x200,0,0)
                pointer(0x201,0,1)
                try:
                    pointer(0x200,16,1)
                    time.sleep(.16)
                finally:
                    pointer(0x202,16,0)
            finally:
                win32api.SetCursorPos(original_pointer)
            time.sleep(.2)
            print("Retouch controls",word(152),word(156),word(752),control("EditCount").window_text(),
                  control("Feedback").window_text(),flush=True)
            until(lambda:word(156)==1 and word(152)==track and acknowledged(),1)
            if person:
                until(lambda:word(15764)==ord("A") and badge((255,207,112)),1)
            mesh.toggle()
            until(lambda:word(132)==(4 if person else 0) and acknowledged() and not gui.IsWindowVisible(overlay),1)
            measure("dragWithoutLines",True,start)
            sculpted=image()
            delta=difference(base,sculpted)
            require(delta>.05 and state()==paused_at,"drag did not alter paused pixels")
            print("Paused drag, no mesh",delta,flush=True)
            control("UndoEdit").invoke()
            until(lambda:word(156)==0 and difference(base,image())<.007,1)
            control("RedoEdit").invoke()
            until(lambda:word(156)==1 and difference(sculpted,image())<.007,1)
            control("Original").set_focus()
            try:
                gui.PostMessage(panel,0x100,0x20,0x390001)
                until(lambda:header()[0]==6 and difference(base,image())<.007,1)
            finally:
                gui.PostMessage(panel,0x101,0x20,0xC0390001)
            until(lambda:acknowledged() and difference(sculpted,image())<.007,1)
            require(state()==paused_at,"editing moved paused frame")
            print("Undo, redo and original comparison restored pixels",flush=True)
            if person: until(lambda:word(124)==track,1)
            send(h,0x400,0x5007,2)
            until(lambda:state()[0]==2)
            until(lambda:state()[1]>=10000)
            checks=0
            while state()[1]<14000:
                require(word(152)==track and word(752)==track and word(156)==1,"edit lost during movement")
                checks+=1
                time.sleep(.1)
            if person:
                until(lambda:state()[1]>=15500,3)
                excluded=other_letter=0
                while state()[1]<16800:
                    if word(40)==1 and word(748)==1:
                        require(word(124)<0 and word(752)!=track and word(156)==1,"wrong person edited")
                        if mem[15760]==ord("B") and word(15764)==ord("A"):
                            other_letter+=1
                        excluded+=1
                    time.sleep(.06)
                require(excluded>=5 and other_letter>=5,"missing B or lost target A")
                until(lambda:word(748)==0 and word(156)==1,1.1)
                require(not mem[15760] and word(15764)==ord("A"),"stale label or lost target on empty frame")
                until(lambda:state()[1]>=18000,2)
                until(lambda:word(124)>0 and word(124)!=track and word(752)==track and word(156)==1,1)
                restored=state()[1]-18000
                require(mem[15760]==ord("A") and word(15764)==ord("A"),"restored a different letter")
                print("A -> B -> empty -> A, labeled B samples",other_letter,flush=True)
                if change_movie:
                    mesh.toggle()
                    until(lambda:state()[1]>=21400,4)
                    def both():
                        seq=word(744)
                        names=mem[15760:15762]
                        if seq%2 or word(748)!=2 or set(names)!={65,66} or word(15764)!=65: return False
                        selected=word(752+4*names.index(65))
                        return (selected==track and word(124)>0 and word(120)==2 and word(744)==seq)
                    until(both,2)
                    until(lambda:all(c in legend.window_text() for c in ("A","B")),1)
                    print("A and B displayed together, brush bound to A",flush=True)
                    # Same face at the beginning of a different file. A fresh
                    # session must drop the binding despite the visual match.
                    other=clip.with_name("PotTrace-Face-NewMovie.mp4")
                    with other.open("xb") as file:
                        file.write(clip.read_bytes())
                    owned_clips.append(other.name)
                    state()
                    guard(pid)
                    subprocess.run([str(exe),str(other),"/current","/seek=0"],cwd=folder,timeout=8,check=True,
                                   env=dict(os.environ,WEBVIEW2_USER_DATA_FOLDER=str(case/"webview")))
                    until(lambda:other.name in gui.GetWindowText(h) and send(h,0x400,0x5006)==2,6)
                    until(lambda:word(44)!=1 and not sync.get_toggle_state() and button.window_text()=="开启美颜",3)
                    require(control("EditCount").window_text()=="0 / 24","movie retained brush history")
                    print("Movie switch cleared selection, history and worker",flush=True)
                    return dict(values=results,followSamples=checks,excluded=excluded,restored=restored,switched=True)
                send(h,0x400,0x5007,1)
                until(lambda:state()[0]==1)
                time.sleep(.4)
                before_clear=image()
                control("ResetEdit").invoke()
                until(lambda:word(124)==0 and word(156)==0 and difference(before_clear,image())>.05,1)
                require(mem[15760]==ord("A") and not word(15764),"clear changed movie legend")
                sync.toggle()
                until(lambda:not (word(132)&4) and not word(15760) and not word(15764),1)
                print("Different person skipped",excluded,"same person restored ms",restored,"clear restored pixels",flush=True)
                return dict(values=results,followSamples=checks,excluded=excluded,restored=restored)
            until(lambda:word(152)==0 and word(156)==0,3)
            until(lambda:state()[1]>=17500,4)
            require(checks>=10 and word(152)==0 and word(156)==0,"edit revived after cut")
            print("Face followed through motion and edits cleared on cut",checks,flush=True)
            return dict(values=results,followSamples=checks,delta=delta)

        def cyan(frame):
            r,g,b=frame.split()[:3]
            strength=ImageChops.subtract(ImageChops.darker(g,b),r)
            return strength.point(lambda v:255 if v>40 else 0)

        def toggle_mesh(phase,on):
            start=time.perf_counter()
            mesh.toggle()
            if on:
                reference=cyan(base)
                def visible():
                    pixels=ImageChops.subtract(cyan(image()),reference)
                    return pixels if pixels.histogram()[255]>100 and struct.unpack_from("<i",mem,120)[0]==1 else None
                lines=until(visible,1)
                elapsed=round((time.perf_counter()-start)*1000,1)
                require(elapsed<=1000,"mesh response over 1 second")
                results.append([phase+"Mesh",elapsed,lines.histogram()[255]])
                print(phase+"Mesh",elapsed,lines.histogram()[255],lines.getbbox(),flush=True)
                return lines
            if phase=="playing":
                # Encoder residuals can change the RGB reference even for a
                # stationary subject. Check the actual lines and acknowledgement.
                reference=cyan(base)
                until(lambda:header()[0]==6 and
                      ImageChops.subtract(cyan(image()),reference).histogram()[255]<10,1)
                elapsed=round((time.perf_counter()-start)*1000,1)
                require(elapsed<=1000,"mesh off response over 1 second")
                results.append([phase+"MeshOff",elapsed,0])
                print(phase+"MeshOff",elapsed,flush=True)
            else:
                measure(phase+"MeshOff",False,start)
            until(lambda:struct.unpack_from("<i",mem,112)[0]==0,1)

        motion=None
        effects=("Lift",) if light_only else ("Smooth","Lift","Slim","SmallFace","Eyes")
        for phase in (("paused",) if pause_first else ("playing","paused")):
            if phase=="paused" and not pause_first:
                until(lambda:state()[1]>=17500)
                send(h,0x400,0x5007,1)
                until(lambda:state()[0]==1)
                time.sleep(1.1)
                paused_base=image()
                print("Paused reference drift",difference(base,paused_base),flush=True)
                base=paused_base
            before=state()
            def marker():
                return ImageGrab.grab(bbox=(x+w//100,y+t*92//100,x+w//10,y+t*98//100),
                                      all_screens=True).tobytes()
            stamp=marker()
            for key in effects:
                if key!=effects[0] or (phase=="paused" and not pause_first):
                    start=time.perf_counter()
                    sliders[key].SetValue(100)
                    measure(phase+key,True,start)
                start=time.perf_counter()
                sliders[key].SetValue(0)
                measure(phase+key+"Off",False,start)
                if phase=="playing" and key==effects[-1]:
                    # The encoder may choose a different reference after motion.
                    # Compare the static pose before, then re-baseline at pause.
                    toggle_mesh(phase,True)
                    toggle_mesh(phase,False)
                    toggle_mesh("beforeMotion",True)
                    sliders[key].SetValue(80)
                    until(lambda:state()[1]>=10000)
                    initial=header()
                    # The player clock and desktop presentation need not be in
                    # phase. Sample throughout the sweep to measure full travel.
                    centers=[]
                    chin_edges=[]
                    deadline=time.perf_counter()+5
                    while state()[1]<13900 and time.perf_counter()<deadline:
                        frame=ImageGrab.grab(bbox=(x,y+t//4,x+w,y+t//2),all_screens=True)
                        lines=cyan(frame)
                        if lines.histogram()[255]>100:
                            bounds=lines.getbbox()
                            centers.append((bounds[0]+bounds[2])//2)
                            if sideways: chin_edges.append(bounds[0])
                        time.sleep(.1)
                    until(lambda:state()[1]>=14000)
                    current=header()
                    motion=dict(completed=current[17]-initial[17],processed=current[3]-initial[3],
                                late=current[4]-initial[4],meshCenters=centers)
                    print("Moving portrait",motion,flush=True)
                    require(len(centers)>=8,"not enough visible mesh samples")
                    travel=max(centers)-min(centers)
                    expected=w*(620/1280 if distant else 28/384)
                    require(.75*expected<travel<1.25*expected,"grid did not follow portrait")
                    require(motion["processed"]>0 and motion["completed"]>0,"no motion processing")
                    if distant or sideways:
                        require(motion["processed"]>=.95*motion["completed"],"face lost during motion")
                    if sideways:
                        reach=max(chin_edges)-min(chin_edges)
                        print("Visible sideways jaw",min(chin_edges),max(chin_edges),"travel",reach,flush=True)
                        require(.75*expected<reach<1.25*expected and min(chin_edges)>.12*w and
                                max(chin_edges)<.42*w,"sideways jaw detached")
                    # Keep the same command active through a cut to solid gray.
                    until(lambda:header()[0]==2 and struct.unpack_from("<i",mem,112)[0]==0 and
                          not cyan(image()).getbbox(),3)
                    until(lambda:struct.unpack_from("<i",mem,120)[0]==1 and
                          cyan(image()).histogram()[255]>100,3)
                    print("Mesh cleared on empty frame and reacquired",flush=True)
                    sliders[key].SetValue(0)
                    mesh.toggle()
                    until(lambda:header()[0]==6)
                    until(lambda:struct.unpack_from("<i",mem,112)[0]==0,1)
            if phase=="playing":
                require(state()[1]>before[1] and state()[0]==2 and stamp!=marker(),"playback stalled")
            else:
                lines=toggle_mesh(phase,True)
                if pause_first:
                    # Address only the dedicated panel. Never send global keys.
                    control("Original").set_focus()
                    try:
                        gui.PostMessage(panel,0x100,0x20,0x390001)
                        until(lambda:header()[0]==6 and difference(base,image())<.007,1)
                    finally:
                        gui.PostMessage(panel,0x101,0x20,0xC0390001)
                    until(lambda:struct.unpack_from("<i",mem,120)[0]==1 and
                          cyan(image()).histogram()[255]>100,1)
                    print("Original comparison hid and restored mesh",flush=True)
                if not light_only:
                    sliders["Eyes"].SetValue(100)
                    sliders["Slim"].SetValue(100)
                    def moved():
                        changed=ImageChops.subtract(cyan(image()),cyan(base))
                        return (changed.histogram()[255]>100 and
                                ImageChops.difference(lines,changed).histogram()[255]>100)
                    until(moved,1)
                    sliders["Eyes"].SetValue(0)
                    sliders["Slim"].SetValue(0)
                    until(lambda:ImageChops.difference(lines,ImageChops.subtract(
                        cyan(image()),cyan(base))).histogram()[255]<30,1)
                toggle_mesh(phase,False)
                require(before==state() and before[0]==1 and stamp==marker(),"pause changed")
        if pause_first and not light_only:
            require(state()==paused_at,f"position changed on first enable {paused_at} -> {state()}")
            deltas=[]
            for strength in range(5,101,5):
                start=time.perf_counter()
                sliders["Eyes"].SetValue(strength)
                if strength%20==0:
                    deltas.append(difference(base,image()))
                time.sleep(max(0,.05-(time.perf_counter()-start)))
            until(lambda:difference(base,image())>.74,1)
            elapsed=(time.perf_counter()-start)*1000
            print("Continuous input",deltas,"last value ms",round(elapsed,1))
            require(elapsed<1000 and len({round(v,2) for v in deltas})>=3,"drag did not update")
            results.append(["dragFinal",round(elapsed,1),deltas])
            require(state()==paused_at and marker()==stamp,"drag changed paused frame")
        print("Counters",header())
        sliders[effects[-1]].SetValue(100)
        until(lambda:difference(base,image())>.05,1)
        mem.close()
        mem=None
        for attempt in range(3 if studio else 1):
            start=time.perf_counter()
            button.invoke()
            measure("disable",False,start)
            until(lambda:button.window_text()=="开启美颜")
            start=time.perf_counter()
            button.invoke()
            measure("pausedStart",True,start)
            require(state()==before and stamp==marker(),"paused restart changed frame")
        start=time.perf_counter()
        gui.PostMessage(panel,0x10,0,0)
        measure("panelClose",False,start)
        until(lambda:not gui.IsWindow(panel))
        until(lambda:active() and active()["IsValid"])
        played=active()["PlayedMs"]
        time.sleep(.8)
        require(active()["PlayedMs"]==played and state()==before and abs(played-before[1])<100,
                "statistics drift")
        return dict(values=results,played=played,position=before[1],motion=motion)
    finally:
        if mem:mem.close()
        if panel and gui.IsWindow(panel) and Path(psutil.Process(win32process.GetWindowThreadProcessId(panel)[1]).exe())==pane:
            gui.PostMessage(panel,0x10,0,0)
            until(lambda:not gui.IsWindow(panel),4)
        if change_movie and player.poll() is None:
            # A graph rebuild can briefly replace the title or the window.
            # Reconfirm both process and fixture before asking it to close.
            h=until(lambda:next((e["hwnd"] for e in windows(pid) if e["cls"]=="PotPlayer64" and
                    any(title in gui.GetWindowText(e["hwnd"]) for title in owned_clips)),None),4)
        if h and player.poll() is None and gui.IsWindow(h) and win32process.GetWindowThreadProcessId(h)[1]==pid and any(
                title in gui.GetWindowText(h) for title in owned_clips):
            gui.SetWindowPos(h,-2,0,0,0,0,0x13)
            gui.PostMessage(h,0x10,0,0)
            print("Test player exit",player.wait(8))
        if player.poll() is not None and ini.resolve()==ini and ini.stat().st_size==0:
            require(not any((p.info["name"] or "").lower()=="potplayermini64.exe"
                            for p in psutil.process_iter(["name"])),"test INI empty with player running")
            temp=ini.with_suffix(".ini.restore")
            with temp.open("xb") as stream: stream.write(saved_ini)
            if ini.stat().st_size==0:
                temp.replace(ini)
                print("Restored empty test INI from pre-run copy")

PORTRAIT = "88431cd9653ccd539741b555fb0a46b61558b301d4110412b5bc28b5e3ea6cb5"

if __name__=="__main__":
    parser=argparse.ArgumentParser()
    parser.add_argument("folder",type=Path)
    parser.add_argument("case",type=Path)
    parser.add_argument("--fps",type=int,choices=(30,60),default=30)
    parser.add_argument("--pause-first",action="store_true")
    fixture_kind=parser.add_mutually_exclusive_group()
    fixture_kind.add_argument("--chroma-blocks",action="store_true")
    fixture_kind.add_argument("--distant",action="store_true")
    fixture_kind.add_argument("--sideways",action="store_true")
    fixture_kind.add_argument("--retouch",action="store_true")
    fixture_kind.add_argument("--person",action="store_true")
    fixture_kind.add_argument("--body",action="store_true")
    parser.add_argument("--change-movie",action="store_true")
    args=parser.parse_args()
    if args.change_movie and not args.person:
        parser.error("--change-movie requires --person")
    import tempfile
    lab=Path(tempfile.mkdtemp(prefix="beauty-face-",dir=OUT))
    clip=lab/f"PotTrace-Face-{args.fps}.mp4"
    if args.chroma_blocks:
        block_fixture(clip,args.fps)
    else:
        fixture(clip,args.fps,args.distant,args.sideways,args.person,args.body)
    result=run(args.folder,args.case,clip,args.pause_first or args.retouch or args.person or args.body,args.chroma_blocks,args.distant,
               args.retouch or args.person,args.sideways,args.person,args.change_movie,args.body)
    (lab/"measure.json").write_text(json.dumps(result))
    print(lab.name,result)
