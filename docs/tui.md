# Terminal UI

Run `tess --run examples/tui.csec` in an ANSI-compatible terminal. Enter
`+` or `-` followed by Enter to change the displayed level, or `q` to quit.
The example simulates a volume control and leaves system audio unchanged.

The functions return strings so you can compose a screen before printing it.

```tessera
import std.tui

def main(): Int {
    print(tuiClear());
    println(tuiColor("Build", 45));
    println(tuiProgress(75, 8));
    println(tuiItem("Continue", true));
    println(tuiItem("Cancel", false));
    return 0;
}
```

| Function | Result |
| --- | --- |
| `tuiClear()` | Clear the screen and move to the top left. |
| `tuiMove(row, column)` | Move to a one-based position. Returns an empty string for nonpositive coordinates. |
| `tuiEraseLine()` | Clear the current line and return to its start. |
| `tuiColor(text, color)` | Set foreground color 0–255, print the text and restore the default foreground. Other indices leave text unchanged. |
| `tuiItem(label, selected)` | Prefix a selected item with `> ` and use reverse video. Unselected items have two leading spaces. |
| `tuiProgress(percent, width)` | Render an ASCII bar such as `[######--]`. Clamp percent to 0–100 and round filled cells down. Width excludes brackets and must be 1–4096, otherwise the result is empty. |

Use trusted labels and text. Control characters pass through unchanged.
Redirected output retains escape sequences. Input uses the existing
`readLine()` function and requires Enter.
