# std.tui

[Standard library](README.md) · [Source](../../lib/std/tui.csec)

Compose strings for an ANSI terminal. Call `print` or `println` to display them. See the [interactive example](../tui.md).

```tessera
import std.tui

def main(): Int {
    println(tuiColor("Build", 45));
    println(tuiProgress(75, 8));
    println(tuiItem("Continue", true));
    return 0;
}
```

## Functions

| Signature | Behavior |
| --- | --- |
| `tuiClear(): String` | Clear the screen and move the cursor home. |
| `tuiMove(row: Int, column: Int): String` | Move to a one-based row and column. Returns an empty string if either is below 1. |
| `tuiEraseLine(): String` | Erase the entire line and return to its start. |
| `tuiColor(text: String, color: Int): String` | Apply foreground color 0–255 and restore the default foreground. Other values leave the text unchanged. |
| `tuiItem(label: String, selected: Boolean): String` | Show a selected label in reverse video with a leading `> `, or indent by two spaces. |
| `tuiProgress(percent: Int, width: Int): String` | Render a bracketed bar such as `[######--]`. Percent is clamped to 0–100. Width excludes brackets and must be 1–4096, otherwise the result is empty. |
