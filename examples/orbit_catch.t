import std.io
import std.window
import std.graphics
import std.input
import std.gui

def main(): Int {
    if (windowOpen(800, 540, "Orbit Catch", 60) == 0) { return 1; }
    val ink = 856353;
    val mint = 5952725;
    val gold = 16763745;
    val white = 15331839;
    var paddle = 400.0;
    var x = 400;
    var y = 88.0;
    var score = 0;
    var lives = 3;
    var speed = 220.0;
    var seed = 17;
    var frames = 0;
    if (commandLineArgCount() > 1) { frames = parseInt(commandLineArg(1), 0); }
    while (windowShouldClose() == 0) {
        var dt = frameSeconds();
        if (dt > 0.05) { dt = 0.05; }
        if (keyDown(263) != 0 or keyDown(65) != 0) { paddle = paddle - dt * 510.0; }
        if (keyDown(262) != 0 or keyDown(68) != 0) { paddle = paddle + dt * 510.0; }
        if (paddle < 60.0) { paddle = 60.0; }
        if (paddle > 740.0) { paddle = 740.0; }
        val px: Int = paddle;
        if (lives > 0) {
            y = y + speed * dt;
            if (y >= 470.0) {
                if (x >= px - 60 and x <= px + 60) {
                    score = score + 1;
                } else {
                    lives = lives - 1;
                }
                seed = (seed * 109 + 89) % 997;
                x = 40 + seed % 720;
                y = 88.0;
            }
        }
        beginFrame(ink);
        var i = 0;
        while (i < 65) {
            drawCircle((i * 199) % 800, 76 + (i * 137) % 420, 1.5, 3427158);
            i = i + 1;
        }
        drawRect(0, 0, 800, 64, 1581629);
        drawText("ORBIT CATCH", 24, 21, 22, mint);
        drawText("Score  " + score, 210, 22, 20, white);
        drawText("Lives  " + lives, 350, 22, 20, gold);
        drawText("Speed", 480, 24, 16, white);
        speed = guiSlider(542, 22, 116, 20, speed, 140.0, 480.0);
        if (guiButton(682, 16, 96, 32, "RESTART") != 0 or keyPressed(82) != 0) {
            score = 0;
            lives = 3;
            paddle = 400.0;
            x = 400;
            y = 88.0;
            seed = 17;
        }
        if (lives > 0) {
            val py: Int = y;
            drawCircle(x, py, 17.0, 7294265);
            drawCircle(x, py, 11.0, gold);
            drawCircle(x - 3, py - 4, 3.0, white);
        } else {
            drawText("GAME OVER", 275, 230, 40, gold);
            drawText("Press R to restart", 304, 290, 20, white);
        }
        drawRect(px - 60, 481, 120, 12, mint);
        drawText("A / D   or   LEFT / RIGHT", 280, 510, 16, white);
        endFrame();
        if (frames > 0) {
            frames = frames - 1;
            if (frames == 0) { break; }
        }
    }
    windowClose();
    return 0;
}
