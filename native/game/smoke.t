import std.window
import std.graphics
import std.input
import std.gui
import std.audio

def main(): Int {
    if (windowOpen(400, 300, "Tessera smoke", 60) == 0) { return 1; }
    beginFrame(0);
    begin3D(3.0, 3.0, 3.0, 0.0, 0.0, 0.0);
    drawCube(0.0, 0.0, 0.0, 1.0, 16711680);
    end3D();
    guiPanel(10, 10, 140, 100, "Panel");
    val speed = guiSlider(20, 46, 100, 20, 0.5, 0.0, 1.0);
    val clicked = guiButton(20, 72, 100, 24, "Test");
    drawCircle(mouseX(), mouseY(), 5.0, 16777215);
    endFrame();
    windowClose();
    if (speed < 0.0 or speed > 1.0) { return 2; }
    if (audioOpen() == 0) {
        if (commandLineArgCount() > 1) { return 3; }
        return 0;
    }
    val invalid = soundLoad(-1, "invalid");
    if (commandLineArgCount() > 1) {
        if (soundLoad(0, commandLineArg(1)) == 0) {
            audioClose();
            return 4;
        }
        soundPlay(0);
        soundFree(0);
    }
    audioClose();
    if (invalid != 0) { return 5; }
    return 0;
}
