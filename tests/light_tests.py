#!/usr/bin/env python3
"""
Автотест герметичности света в комнатах.

Для каждой формы (куб, цилиндр, шестигранник, пирамида, конус, шар, тор) строятся тестовые сцены, снимаются кадры
через `engine --shot` и измеряется яркость пикселей:

  * лампа ВНУТРИ закрытой комнаты  -> снаружи абсолютно темно, внутри светло;
  * лампа СНАРУЖИ                  -> внутри абсолютно темно, снаружи светло;
  * СОЛНЦЕ                         -> внутри темно (крыша и стены не пропускают), снаружи светло, комната отбрасывает тень;
  * сшитые комнаты                 -> свет идёт только через проём; если сшивка выключена — сквозь стену не проходит ничего;
  * КОНТРОЛЬ: та же сцена без комнаты — кадры обязаны быть яркими (иначе тест ничего не проверяет);
  * то же с ВЫКЛЮЧЕННОЙ изоляцией зон (roomlight 0): герметичность должны обеспечить одни теневые карты.

Запуск:   python3 tests/light_tests.py --engine path/to/engine        (нужен Pillow: pip install pillow)
На Linux без дисплея скрипт сам запустится под xvfb-run (установите xvfb). На Windows/macOS нужен обычный дисплей.
"""
import argparse, os, re, shutil, subprocess, sys, tempfile

def head(ambient="0,0,0", sun=0.0, sundir=(210, 40), iso=1, roomamb=0.0, shadows=1, res=2048, dist=60):
    return (f"scene 2\ngame scripts/game.lua\nnext -\nambient {ambient}\nsun {sun}\nsundir {sundir[0]} {sundir[1]}\n"
            f"shadows {shadows} {res} {dist}\nroomlight {iso} {roomamb}\n")

class Scene:
    def __init__(s, **kw): s.h = head(**kw); s.lines = []; s.n = 0
    def add(s, name, mesh="cube", pos=(0, 0, 0), scale=(1, 1, 1), color="0.7,0.7,0.7", extra=""):
        s.n += 1
        s.lines.append(f"e id={s.n} parent=-1 owner=-1 name={name} type=mesh mesh={mesh} pos={pos[0]},{pos[1]},{pos[2]} "
                       f"scale={scale[0]},{scale[1]},{scale[2]} color={color} body=1 dynamic=0 {extra}")
    def room(s, name, mesh="cube", pos=(0, 2, 0), scale=(8, 4, 8), wall=0.3, shape=None, stitch=1):
        ex = f"room=1 wall={wall} stitch={stitch}" + (f" shape={shape}" if shape else "")
        s.add(name, mesh, pos, scale, "0.7,0.45,0.35", ex)
    def lamp(s, pos, intensity=3.0, rng=30):
        s.n += 1
        s.lines.append(f"e id={s.n} parent=-1 owner=-1 name=Lamp type=light mesh=none pos={pos[0]},{pos[1]},{pos[2]} "
                       f"color=1,1,1 intensity={intensity} range={rng} shadow=1")
    def floor(s): s.add("Floor", "cube", (0, -0.5, 0), (80, 1, 80), "0.7,0.7,0.7")
    def save(s, path): open(path, "w").write(s.h + "\n".join(s.lines) + "\n")

FORMS = {  # имя: (mesh, scale, pos, shape, позиция лампы внутри, камера внутри)
    "box":      ("cube", (8, 4, 8), (0, 2, 0), None, (0, 3, 0), "-2,1.7,0,270,0"),
    "cylinder": ("cube", (10, 5, 10), (0, 2.5, 0), "24,8,0.3,1", (0, 3, 0), "-3,2.5,0,270,0"),
    "prism6":   ("cube", (10, 5, 10), (0, 2.5, 0), "6,8,0.3,0", (0, 3, 0), "-3,2.5,0,270,0"),
    "pyramid":  ("cone", (10, 7, 10), (0, 3.5, 0), "4,8,0.3,0", (0, 2.5, 0), "-2,1.7,0,270,0"),
    "cone":     ("cone", (10, 7, 10), (0, 3.5, 0), "24,8,0.3,1", (0, 2.5, 0), "-2,1.7,0,270,0"),
    "sphere":   ("sphere", (10, 10, 10), (0, 5, 0), "24,12,0.3,1", (0, 5, 0), "-3,5,0,270,0"),
    "torus":    ("torus", (14, 14, 14), (0, 3.6, 0), "28,14,0.5,1", (3.5, 3.6, 0), "3.5,3.6,-2,180,0"),
}
OUT_VIEWS = {"out_a": "22,1.7,0,90,-8", "out_b": "0,1.7,22,0,-8", "out_top": "0,14,12,0,-45"}

def build(tmp):
    os.makedirs(f"{tmp}/scenes", exist_ok=True); cases = []   # (имя кадра, сцена, камера, ожидание: dark|lit)
    for form, (mesh, sc, pos, shape, lamp, cam_in) in FORMS.items():
        for tag, iso in (("", 1), ("_noiso", 0)):
            s = Scene(iso=iso); s.floor(); s.room("Room", mesh, pos, sc, 0.3, shape); s.lamp(lamp, 3.0, 40); s.save(f"{tmp}/scenes/in_{form}{tag}.scene")
            for v, cam in OUT_VIEWS.items(): cases.append((f"lamp_inside_{form}{tag}_{v}", f"in_{form}{tag}", cam, "dark"))
            cases.append((f"lamp_inside_{form}{tag}_in", f"in_{form}{tag}", cam_in, "lit"))
        s = Scene(); s.floor(); s.lamp(lamp, 3.0, 40); s.save(f"{tmp}/scenes/in_{form}_ctrl.scene")           # контроль без комнаты
        for v, cam in OUT_VIEWS.items(): cases.append((f"lamp_inside_{form}_ctrl_{v}", f"in_{form}_ctrl", cam, "lit"))
    # лампа снаружи, наблюдатель внутри
    for tag, iso in (("", 1), ("_noiso", 0)):
        s = Scene(iso=iso); s.floor(); s.room("Room"); s.lamp((6.5, 3, 0)); s.save(f"{tmp}/scenes/out_box{tag}.scene")
        for v, cam in (("in_e", "0,1.7,0,270,0"), ("in_down", "0,2.5,0,270,-35")): cases.append((f"lamp_outside_box{tag}_{v}", f"out_box{tag}", cam, "dark"))
        cases.append((f"lamp_outside_box{tag}_out_lit", f"out_box{tag}", "12,1.7,8,37,-10", "lit"))
    s = Scene(); s.floor(); s.lamp((6.5, 3, 0)); s.save(f"{tmp}/scenes/out_box_ctrl.scene")
    for v, cam in (("in_e", "0,1.7,0,270,0"), ("in_down", "0,2.5,0,270,-35")): cases.append((f"lamp_outside_box_ctrl_{v}", "out_box_ctrl", cam, "lit"))
    # солнце
    for tag, iso in (("", 1), ("_noiso", 0)):
        s = Scene(iso=iso, sun=1.0); s.floor(); s.room("Room"); s.save(f"{tmp}/scenes/sun_box{tag}.scene")
        for v, cam in (("in", "0,1.7,0,270,0"), ("in_up", "0,1.7,0,0,60")): cases.append((f"sun_box{tag}_{v}", f"sun_box{tag}", cam, "dark"))
        cases.append((f"sun_box{tag}_out_lit", f"sun_box{tag}", "14,5,14,45,-20", "lit"))
    s = Scene(sun=1.0); s.floor(); s.save(f"{tmp}/scenes/sun_box_ctrl.scene")
    for v, cam in (("in", "0,1.7,0,270,0"), ("in_up", "0,1.7,0,0,60")): cases.append((f"sun_box_ctrl_{v}", "sun_box_ctrl", cam, "lit"))
    # две комнаты с проходом (лампа в первой); без сшивки сквозь стену не должно пройти ничего
    s = Scene(); s.floor(); s.room("A", "cube", (0, 2, 0), (8, 4, 8)); s.room("B", "cube", (7, 1.3, 0), (8, 2.6, 2)); s.lamp((-1.5, 3, 0), 3.0, 30); s.save(f"{tmp}/scenes/stitched.scene")
    s = Scene(); s.floor(); s.room("A", "cube", (0, 2, 0), (8, 4, 8)); s.room("B", "cube", (7, 1.3, 0), (8, 2.6, 2), 0.3, None, 0); s.lamp((-1.5, 3, 0), 3.0, 30); s.save(f"{tmp}/scenes/unstitched.scene")
    cases += [("stitched_out", "stitched", "0,1.7,16,0,-8", "dark"), ("unstitched_out", "unstitched", "0,1.7,16,0,-8", "dark"),
              ("stitched_B_sees_light_through_door", "stitched", "9,1.3,0,90,0", "lit"),
              ("unstitched_B_is_dark", "unstitched", "9,1.3,0,90,0", "dark"), ("unstitched_B_east_is_dark", "unstitched", "5,1.3,0,270,0", "dark")]
    return cases

def lum(path, bottom=1.0):
    from PIL import Image
    im = Image.open(path).convert("RGB"); w, h = im.size; px = im.crop((0, int(h * (1 - bottom)), w, h)).getdata()
    t = 0.0; mx = 0.0; n = 0
    for r, g, b in px: l = 0.299 * r + 0.587 * g + 0.114 * b; t += l; mx = max(mx, l); n += 1
    return t / n, mx

def main():
    ap = argparse.ArgumentParser(); ap.add_argument("--engine", default="./engine"); ap.add_argument("--keep", action="store_true", help="не удалять кадры")
    a = ap.parse_args(); engine = os.path.abspath(a.engine)
    if sys.platform.startswith("linux") and not os.environ.get("DISPLAY") and not os.environ.get("MINI_UNDER_XVFB"):
        if shutil.which("xvfb-run"):
            env = dict(os.environ, MINI_UNDER_XVFB="1", LIBGL_ALWAYS_SOFTWARE="1")
            sys.exit(subprocess.call(["xvfb-run", "-a", "-s", "-screen 0 800x600x24", sys.executable, __file__] + sys.argv[1:], env=env))
        print("Нет DISPLAY и xvfb-run: установите xvfb (sudo apt install xvfb)"); sys.exit(2)
    tmp = tempfile.mkdtemp(prefix="lighttest_"); os.makedirs(f"{tmp}/shots")
    cases = build(tmp); fails = 0; rows = []
    for name, scene, cam, expect in cases:
        out = f"{tmp}/shots/{name}.png"
        subprocess.run([engine, "--shot", out, "--scene", f"scenes/{scene}.scene", "--cam", cam, "--size", "480x270"], cwd=tmp, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if not os.path.exists(out): rows.append((name, expect, -1, -1, "NO IMAGE")); fails += 1; continue
        bottom = 0.55 if ("_out_" in name or name.endswith("_out")) and "lit" not in name else 1.0   # для внешних видов небо не считаем
        m, mx = lum(out, bottom)
        ok = (m < 1.5 and mx < 12) if expect == "dark" else (m > 12)
        rows.append((name, expect, m, mx, "ok" if ok else "FAIL")); fails += 0 if ok else 1
    for r in rows: print(f"{r[0]:48s} expect={r[1]:4s} mean={r[2]:7.2f} max={r[3]:6.1f}  {r[4]}")
    print(f"\n{len(rows) - fails}/{len(rows)} passed" + ("" if fails else "  — свет не проходит сквозь стены ни внутрь, ни наружу"))
    if a.keep: print("кадры:", f"{tmp}/shots")
    else: shutil.rmtree(tmp, ignore_errors=True)
    sys.exit(1 if fails else 0)

if __name__ == "__main__":
    main()
