<p align="center"><img src="assets/logo.svg" width="112" alt="A drop of blood with a wrench cut out of it"></p>

<h1 align="center">Blood Toolbox</h1>

<p align="center">Snip, record and automate your screen.<br>A small Windows app that waits by the clock, written in <a href="https://github.com/anomalyco/blood">Blood</a>.</p>

<p align="center"><a href="https://github.com/devyo1/blood-toolbox/raw/main/assets/tour.mp4"><img src="assets/tour.webp" width="860" alt="A tour of Blood Toolbox: the panel, snipping a window, marking it up, copying text from a picture, recording the screen, running a macro and using a text shortcut"></a></p>

<p align="center"><a href="https://github.com/devyo1/blood-toolbox/raw/main/assets/tour.mp4"><b>Download it with sound</b></a> &nbsp;·&nbsp; <a href="#get-it">Get it</a> &nbsp;·&nbsp; <a href="#shortcuts">Shortcuts</a> &nbsp;·&nbsp; <a href="#privacy">Privacy</a></p>

## What it does

<table>
<tr>
<td width="50%" valign="top"><img src="assets/snip.png" alt="A snipped window, and a notice that says it was copied"><br><b>Snip anything</b><br>Drag an area or click a window. It's on your clipboard right away, and one click expands, saves or pins it.</td>
<td width="50%" valign="top"><img src="assets/markup.png" alt="A snip with a red arrow and a yellow box drawn on it"><br><b>Mark it up</b><br>Draw arrows, boxes and lines, or cover what's private.</td>
</tr>
<tr>
<td width="50%" valign="top"><img src="assets/record.png" alt="Video settings, the bar with the Stop button, and a finished recording"><br><b>Record your screen</b><br>An area, a window or a whole monitor, up to 60 fps. Add your microphone, your webcam, or the sound of just one app.</td>
<td width="50%" valign="top"><img src="assets/macros.png" alt="The list of macros, each with a shortcut and a Run button"><br><b>Let macros do the typing</b><br>Record the steps once and run them with a shortcut. Macros are plain text you can read and change.</td>
</tr>
</table>

It also copies text out of pictures, picks colors, pins snips on top of other windows, and turns short codes like `:mail` into full text in any program. While it waits, it uses about 6 MB of memory.

## Get it

You need Windows 10 or 11, [Blood](https://github.com/anomalyco/blood) and the Clang compiler from [LLVM](https://llvm.org).

```sh
git clone https://github.com/devyo1/blood-toolbox
cd blood-toolbox
blood build toolbox.main -o toolbox.exe
```

Start `toolbox.exe`, then click the drop by the clock. If Windows hides it, press the small arrow there and drag the drop next to the clock.

## Shortcuts

| Tool | Shortcut to begin with |
|---|---|
| Snip an area or a window | <kbd>PrtSc</kbd> |
| Snip the full screen | <kbd>Shift</kbd> + <kbd>PrtSc</kbd> |
| Copy text from an area | <kbd>Ctrl</kbd> + <kbd>Shift</kbd> + <kbd>PrtSc</kbd> |
| Start and stop recording | <kbd>Ctrl</kbd> + <kbd>Alt</kbd> + <kbd>R</kbd> |
| Open the panel | <kbd>Ctrl</kbd> + <kbd>Alt</kbd> + <kbd>B</kbd> |
| Stop a running macro | <kbd>Ctrl</kbd> + <kbd>Alt</kbd> + <kbd>End</kbd> |

Under **Tools**, click a shortcut to change it, and star up to three tools for the main panel. Rest the pointer on a tool to see what it does.

## Privacy

- **Your files stay on your computer.** Only `discord` steps in a macro use the internet, and only with a link you added yourself.
- **The webcam is off until you turn it on.** Even then it only opens while a recording runs, and the bar with the Stop button says that it's on.
- **The keyboard is only watched** while you have a text shortcut, or while you record a macro.
- **Recording a macro keeps everything you type, passwords too.** Change such a line to `type "{password}"`, and the toolbox asks for it each time instead.

## More about each tool

<details>
<summary><b>Snips</b></summary>

<br>

While choosing, <kbd>Enter</kbd> takes the whole monitor, and <kbd>Esc</kbd> or a right click cancels. While picking a color, the arrow keys move by one pixel.

The notice after a snip stays while the pointer is on it. In the viewer, <kbd>Ctrl</kbd> + <kbd>Z</kbd> takes back the last mark. Drag a pin to move it, turn the wheel to resize it, and double-click to close it.

**Same area** takes the last snip's area again. **Snip in 3 s** gives you time to open a menu first.

The library keeps the last 24. To keep every picture, turn on **Save every picture** under Tools > Saving and names, and choose a folder.

Files are named by what is in them, like `Chrome - Order confirmation.png`. This happens on your computer, and you can switch it off.

</details>

<details>
<summary><b>Recordings</b></summary>

<br>

Press Record, then drag an area, click a window, or press Full screen in the bar at the top. Each recording is saved as an MP4 file and copied as well. It stays on one monitor, and the bar with the Stop button never shows in the video.

**Tools > Video settings** has the sounds, the webcam, the mouse pointer, the smoothness and the quality. If the app you chose to record sound from isn't open yet, its sound joins in once it is. Recording one app needs Windows 10 version 2004 or newer.

If Windows blocks the webcam, allow desktop apps under Windows Settings > Privacy > Camera.

</details>

<details>
<summary><b>Macros</b></summary>

<br>

Press Macros on the panel, then Record, do the thing once, and press Stop. You can also write one yourself:

```
use "Orders"
click "Customer"
type "Juniper & Co."
press tab
type "Blue enamel mug"
click "Save order"
```

Help, on the Macros page, lists every command. [blood-automate](https://github.com/devyo1/blood-automate), which runs them, explains them in detail.

To post to a Discord channel, copy a webhook link from the channel's settings > Integrations > Webhooks, press Discord on the Macros page, and paste it. Then use `discord "Done" with screenshot`. Anyone who has the link can post in that channel, so keep it to yourself.

</details>

<details>
<summary><b>Shortcut keys</b></summary>

<br>

Keys that nobody types with, like Insert, Home or the number pad, work without Ctrl or Alt. They then stop doing what they did in other programs. If another program already uses a shortcut, Tools shows "Used elsewhere".

</details>

<details>
<summary><b>Where things are kept</b></summary>

<br>

| What | Where |
|---|---|
| Settings, text shortcuts, recent snips | `%APPDATA%\Blood Toolbox` |
| Macros | `Documents\Blood Toolbox\Macros` |
| Saved pictures | `Pictures\Blood Toolbox`, or your own folder |
| Recordings | `Videos\Blood Toolbox`, or your own folder |

</details>

## Work on it

`blood test` runs the tests. The buttons, windows' contents and tools are Blood; `native/` is C and talks to Windows: it draws, freezes the screen and writes the video.

<details>
<summary><b>What is in each file</b></summary>

<br>

| File | What it has |
|---|---|
| `toolbox.blood`, `work.blood` | What the buttons do |
| `panel.blood` | The panel by the clock |
| `library.blood`, `viewer.blood` | The bigger windows |
| `look.blood`, `buttons.blood` | Colors, icons and buttons |
| `settings.blood` | The tools and their shortcuts |
| `scribe.blood` | Turns what you do into a macro |
| `helper.blood` | The second copy, which runs macros and text shortcuts |
| `guide.blood` | The help for macros |
| `naming.blood` | The names of files |
| `desk.blood`, `native/` | The way to Windows |

</details>

It's built on [blood-input](https://github.com/devyo1/blood-input), [blood-screen](https://github.com/devyo1/blood-screen) and [blood-automate](https://github.com/devyo1/blood-automate).

## License

[MIT](LICENSE)
