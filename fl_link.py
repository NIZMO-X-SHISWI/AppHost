bl_info = {
    "name": "FL Studio Link",
    "author": "NIZMO",
    "version": (1, 0, 0),
    "blender": (4, 2, 0),
    "location": "View3D > Sidebar (N) > FL",
    "category": "Animation",
}

import json
import socket

import blf
import bpy
import gpu
from gpu_extras.batch import batch_for_shader

PORT = 9123
sock = None
handle = None
data = {}
last_marker = None
last_seconds = None
last_packet = 0


def fps(scene):
    return scene.render.fps / scene.render.fps_base


def to_frame(scene, seconds):
    return int(round(seconds * fps(scene))) + 1


def redraw():
    for window in bpy.context.window_manager.windows:
        for area in window.screen.areas:
            area.tag_redraw()


def poll():
    global data, last_marker, last_seconds, last_packet
    if sock is None:
        return None

    packet = None
    while True:  # keep only the newest packet
        try:
            packet = sock.recv(1024)
        except OSError:
            break
    if packet is None:
        return 0.02

    try:
        data = json.loads(packet)
    except ValueError:
        return 0.02

    scene = bpy.context.scene
    scene["fl_bpm"] = float(data["bpm"])
    scene["fl_level"] = float(data["level"])  # usable in drivers
    scene.update_tag()

    # Move Blender's playhead only when FL's position changes,
    # so you can still scrub in Blender while FL is stopped.
    if data["seconds"] != last_seconds:
        last_seconds = data["seconds"]
        frame = max(1, to_frame(scene, last_seconds))
        if frame > scene.frame_end:
            scene.frame_end = frame + int(fps(scene) * 10)
        scene.frame_set(frame)

    # Marker button in AppHost
    if last_marker is None:
        last_marker = data["marker"]
    elif data["marker"] != last_marker:
        last_marker = data["marker"]
        if last_marker:
            scene.timeline_markers.new(
                "FL %d" % last_marker, frame=to_frame(scene, data["markerTime"]))

    redraw()
    return 0.02


def rect(shader, x0, y0, x1, y1, color):
    points = ((x0, y0), (x1, y0), (x1, y1), (x0, y0), (x1, y1), (x0, y1))
    shader.uniform_float("color", color)
    batch_for_shader(shader, 'TRIS', {"pos": points}).draw(shader)


def draw_bars():
    """Bar ruler at the bottom of the Timeline / Dope Sheet."""
    if not data or data.get("bpm", 0) <= 0:
        return
    context = bpy.context
    region = context.region
    view = region.view2d
    scene = context.scene

    beat = fps(scene) * 60.0 / data["bpm"] * 4.0 / data["den"]  # frames
    bar = beat * data["num"]
    left = view.region_to_view(0, 0)[0]
    right = view.region_to_view(region.width, 0)[0]

    def x_of(frame):
        return view.view_to_region(frame, 0, clip=False)[0]

    shader = gpu.shader.from_builtin('UNIFORM_COLOR')
    gpu.state.blend_set('ALPHA')
    shader.bind()
    rect(shader, 0, 0, region.width, 22, (0.05, 0.05, 0.08, 0.9))

    pixels_per_bar = x_of(bar + 1) - x_of(1)
    step = 1
    while pixels_per_bar * step < 30:
        step *= 2

    index = max(0, int((left - 1) // bar))
    index -= index % step
    while 1 + index * bar <= right:
        x = x_of(1 + index * bar)
        rect(shader, x, 0, x + 2, 22, (1.0, 0.55, 0.1, 1.0))
        if pixels_per_bar > 80:
            for b in range(1, data["num"]):
                bx = x_of(1 + index * bar + b * beat)
                rect(shader, bx, 0, bx + 1, 8, (0.7, 0.7, 0.7, 0.8))
        blf.position(0, x + 6, 6, 0)
        blf.size(0, 12)
        blf.color(0, 1.0, 1.0, 1.0, 1.0)
        blf.draw(0, str(index + 1))
        index += step
    gpu.state.blend_set('NONE')


def start():
    global sock, last_marker, last_seconds
    stop()
    last_marker = last_seconds = None
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.bind(("127.0.0.1", PORT))
    except OSError:
        s.close()
        print("FL Link: port %d is busy (another Blender open?)" % PORT)
        return
    s.setblocking(False)
    sock = s
    bpy.app.timers.register(poll, persistent=True)


def stop():
    global sock, data
    if bpy.app.timers.is_registered(poll):
        bpy.app.timers.unregister(poll)
    if sock:
        sock.close()
    sock = None
    data = {}


class FL_OT_toggle(bpy.types.Operator):
    bl_idname = "fl.toggle"
    bl_label = "Connect / Disconnect"

    def execute(self, context):
        stop() if sock else start()
        redraw()
        return {'FINISHED'}


class FL_PT_panel(bpy.types.Panel):
    bl_label = "FL Studio Link"
    bl_space_type = 'VIEW_3D'
    bl_region_type = 'UI'
    bl_category = "FL"

    def draw(self, context):
        layout = self.layout
        layout.operator("fl.toggle", text="Disconnect" if sock else "Connect")
        if data:
            layout.label(text="BPM: %.2f   %d/%d" % (data["bpm"], data["num"], data["den"]))
            layout.label(text="Playing" if data["playing"] else "Stopped")
            layout.label(text="Level: %.2f" % data["level"])
        else:
            layout.label(text="Waiting for FL Studio...")


def register():
    global handle
    bpy.utils.register_class(FL_OT_toggle)
    bpy.utils.register_class(FL_PT_panel)
    handle = bpy.types.SpaceDopeSheetEditor.draw_handler_add(
        draw_bars, (), 'WINDOW', 'POST_PIXEL')
    start()


def unregister():
    stop()
    bpy.types.SpaceDopeSheetEditor.draw_handler_remove(handle, 'WINDOW')
    bpy.utils.unregister_class(FL_PT_panel)
    bpy.utils.unregister_class(FL_OT_toggle)


if __name__ == "__main__":
    register()
