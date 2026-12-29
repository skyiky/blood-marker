# Blood Marker

A marker pen for the whole Windows screen that talks to [OpenCode](https://opencode.ai), written in [Blood](https://github.com/anomalyco/blood). Hold a mouse button, mark anything in any app, say a remark and let go. A picture of the mark and your words go to OpenCode, and the answer appears on a card next to the mark.

<img src="docs/blood-marker.png" width="586" alt="A table of services. The slowest time is circled in crimson, and a dark card next to it explains why it's slow, with three replies to pick from.">

[Watch the video](docs/blood-marker.mp4) (49 seconds, with sound, and [captions](docs/blood-marker.vtt)) to see why it exists and what it does.

There's no download, so you [build it yourself](#build-and-run). It's a personal project, only tried on Windows 11, and not made by or connected to the makers of OpenCode, Blood or Hex.

| Do this | To |
| --- | --- |
| Hold the pen button, draw, talk while you still hold it, then let go | Ask or tell OpenCode something about what you marked. A sound says that it's listening, and another one that it stopped. |
| Press Enter, or click the arrow | Send what you said. Until then it waits on the card, so you can correct it. To add to it, hold the pen button on the card and talk. |
| Mark something else while the card waits | Ask about several things at once. You can talk with each mark, and it all goes into the same message. To ask something separate, send or close the first card before you mark. |
| Mark without saying anything | Only open the card, to copy what you marked or ask about it. It goes by itself after a few seconds. |
| Click the two sheets on the card | Copy a picture of what you marked, with the mark on it, at any time while the card is open. Several marks in the same window are in one picture. If they're in different windows, it's the last one. |
| Click a reply, or point at the card and press its number | Answer |
| Click the microphone on the card, talk, and click it again | Ask or reply by voice. You can also hold it, or hold the pen button on the card, and let go when you're done. |
| Type in the card's field | Ask or reply in writing |
| Press Esc while drawing, in the first few seconds after, while correcting, or while pointing at the card | Take the remark back. If OpenCode only started working because of it, it stops. |
| Click the conversation's name on the card | Send it to another conversation |
| Click the × | Close the card. OpenCode carries on. |

The pen button is the mouse's forward button unless you [choose another](#the-pen-button).

The ink moves with its window, hides while the window is covered, and goes when you scroll. If you mark something in an open dropdown, the ink stays with the app behind it once the dropdown closes, and the picture shows both. A mark you make while OpenCode is still working on another joins that work, and both get one answer. If OpenCode asks a question or needs permission, the card shows that too.

## Where remarks go

They go to the conversation where the AI last started working, which is usually the one you last wrote in. If you pick another one on the card, the pen remembers it for that window. The next mark goes to the first of these that fits:

1. The conversation you picked for the same page or file.
2. The one you picked for pages whose titles only differ in numbers, such as two pull requests.
3. The one you picked for other pages of the same site or project.
4. The usual one.

If you picked different conversations for the pages in step 2 or 3, those say nothing, and it's the usual one.

## Build and run

```powershell
git clone https://github.com/skyiky/blood-marker
cd blood-marker
.\build.ps1
.\blood-marker.exe
```

This needs an x86-64 PC (not ARM) with:

- [Blood 0.0.22](https://github.com/anomalyco/blood/releases/tag/v0.0.22) in `%LOCALAPPDATA%\Programs\Blood`. Other versions may not work, because Blood still changes a lot.
- [LLVM 23](https://github.com/llvm/llvm-project/releases) in `%LOCALAPPDATA%\Programs\LLVM-23`.
- Visual Studio's C++ tools with the Windows SDK.
- OpenCode, and [Hex](https://hex.kitlangton.com) with a speech model. Without Hex you can still mark and type.

If Blood or LLVM is somewhere else, change the paths in `dev.ps1`. The build runs the tests first.
A drop of blood appears among the tray icons. Right-click it to change how the pen works:

- **Check my words before sending:** without this, what you said is sent as soon as you let go.
- **Sounds when listening starts and ends**
- **Start with Windows**
- **Pause** and **Quit**

### The pen button

It's the `button` line in `%LOCALAPPDATA%\BloodMarker\settings.txt`, read when the pen starts:

- `forward` or `back`: a quick click still does what it always did, and only holding it draws.
- The name of a key, such as `F13` or `Pause`: the key does nothing else while the pen runs.
- `CapsLock`: a quick tap still switches capitals, when you let go of it, and only holding it draws. This suits a laptop, with one hand on the key and the other on the touchpad.

Put commas between them to use more than one, such as `button = F13, CapsLock`. Side buttons that aren't listed are left alone.

A key suits a mouse button that Windows doesn't know, such as the aim button (DPI Shift, G6) of a Logitech G502. In G HUB, give that button a command that presses F13.

## How it works

```mermaid
flowchart LR
    B[Mouse button] --> I[Ink on the screen]
    B --> S[Picture of the window]
    B --> V[Recording]
    V --> H[Hex, on this PC]
    S --> O[OpenCode]
    H --> O
    O --> C[Card next to the mark]
    C -->|your reply| O
```

1. **Pressing the button** takes a picture of the screen before there's ink on it, and starts recording. If you let go within a quarter of a second, both are thrown away, and a side button works as a normal click.
2. **While you draw**, the line is smoothed behind the pointer. Letting go turns it into its final shape: a ring if you went round something, a gentle curve if it was nearly straight, or else a calmer version of what you drew.
3. **Letting go** cuts the picture down to the marked window and saves the mark up close and the whole window, or only the window if it's small. Marks that share a card each get a picture up close, and one of each window shows them together. Hex turns the recording into text.
4. **OpenCode gets both** through its own `opencode api` command, which also handles signing in. In the conversation you see your words and the pictures. The AI also gets the window's title, in the pictures' file names. Each conversation gets one hidden instruction: keep answers to a mark short, and end them with up to four replies to pick from.
5. **The card follows along** by listening to OpenCode's events, and shows what the AI is doing until the answer is there. If OpenCode restarts meanwhile, the card catches up.

## Privacy

- **What's sent:** your words, the window's title, and the part of the screen where the marked window is. If another window covers some of it, that shows too. The rest of the screen is thrown away right after you let go. OpenCode passes all this on to the AI model that conversation uses, so don't mark anything that model's provider shouldn't see.
- **What isn't sent:** your voice. Hex turns it into text on your PC.
- **Keys:** if Caps Lock is a pen button, Windows tells the pen about every key you press. It ignores and never keeps any but Caps Lock.
- **What's kept while a card is open:** its pictures, in `%LOCALAPPDATA%\BloodMarker\marks`. They're deleted when it closes. What the copy button copies is only kept in memory until then. Recordings are deleted as soon as they're text.
- **What stays:** OpenCode keeps the pictures it was sent as part of the conversation. The titles of windows you picked a conversation for are in `windows.json` in the same folder. To forget them, quit the pen and delete that file. Errors go to `log.txt`.

## Files

The pen is one loop: it takes what happened, moves each mark along, and draws the next picture. Everything that has to wait, such as an answer, runs in the background and is looked at in each round.

| File | Contents |
| --- | --- |
| `main.blood` | Starting: settings, the button and the tray icon |
| `app.blood` | The loop, the pen button, background programs, listening to OpenCode, recordings |
| `mark.blood` | One mark, from the first drop of ink until its card is closed |
| `talk.blood`, `answer.blood` | What's asked of OpenCode, and reading its answers, questions and permission requests |
| `memory.blood` | Which conversation you picked for a window |
| `stroke.blood`, `ink.blood`, `sheet.blood` | The shape of a line, its color and light, and its window |
| `card.blood`, `field.blood`, `words.blood`, `canvas.blood` | The card, its text field, wrapping text, and drawing boxes, shapes and letters |
| `win.blood`, `*.c` | What only Windows can do: windows, the mouse button, screen pictures, the microphone, letters, and running programs |

## Trying it without a mouse

`try.ps1` runs the pen on a page of its own, with a voice from Windows instead of the microphone. It starts a separate OpenCode server and deletes its conversations afterwards, but the questions go to your default model.

```powershell
.\try.ps1 marks
```

You don't see any of it, because it runs on a Windows desktop of its own that's never shown. Add `-show` to watch it on your screen. Only that checks whether the keyboard goes back to the app that had it. `caps`, `mouse` and `key` always use your screen, because Windows only passes real presses to the desktop you see.

Pictures of each step are saved to `blood-marker-try` in the temp folder, or to a folder you add at the end.

| Name | What it does |
| --- | --- |
| `marks` | Marks with a remark, picks a reply, makes two marks in a row, and one without a word |
| `voice` | Marks without a word, picks a conversation, then talks on the card |
| `windows` | Checks which windows a picked conversation is remembered for |
| `needs` | Answers permission requests and questions, also when OpenCode gets the answer first |
| `rough` | Presses Esc and changes the conversation at every possible moment, and restarts OpenCode halfway |
| `check` | Corrects what was said before it's sent. With `-show` it takes the keyboard for a moment. |
| `menu` | Marks something in a dropdown that closes when the card opens. With `-show` it takes the keyboard for a moment. |
| `several` | Makes several marks for one message |
| `caps` | Taps and holds Caps Lock, together with F13. Quit the pen first, and leave the mouse alone. |
| `mouse`, `key` | Uses real mouse and key presses, with the forward button or F13. Quit the pen first. Stops if you move the mouse. |
| `ink`, `card`, `picture` | Draws test marks, cards, or the picture above |
| `sound` | Plays the two sounds for listening, four times |
| `speed` | Measures how long drawing takes |
| `microphone` | Records you for four seconds, and says how loud that was and what Hex understood |

## License

[MIT](LICENSE). The sounds are from [Hex](https://github.com/anomalyco/hex), also [MIT](sound/LICENSE).
