# tadedit: editing the games' graphics

`tadedit` plays a game and lets you edit its graphics while it runs: the
characters' sprites, the background and foreground tiles and the text. Every
change shows in the running game at once. A timeline records what you play
from reset, so you can go back to any frame, see each layer of the picture
there, and change the inputs (a coin, a button held longer) to see how the
game goes from then on. Your edits are saved as a
**patch**, kept apart from your dumps, which the game programs apply when
they start. You can also write out the edited ROM files themselves, in a
zip named after your mod or to burn EPROMs for your board.

```sh
./tadedit --roms ~/roms/toki.zip
./tadedit --roms ~/roms/toki.zip --patch ~/roms/toki.tadpatch   # go on editing a patch
./toki --roms ~/roms/toki.zip --patch ~/roms/toki.tadpatch      # play it
```

It takes the programs' options (`--roms`, `--game`, `--patch`, `--saves`...).
Started without `--roms` (or with one that doesn't open), it opens empty:
open a set there by its path, with *Browse...* (a zip) or *Folder...* (a
folder of sets), or drop its zip on the window. *File > Open ROM...* opens
another set in the same window later, asking first if the edits aren't
saved (a set that doesn't open leaves the one open as it is; the
command line's `--patch` and `--game` are only for the first). *About*,
last on the menu bar, has the version, the licence and the link to the
source.

A set opens with its own patch, the `<set>.tadpatch` that *Save patch*
wrote for it (in `--saves`, else beside the ROMs), when that is there and
no `--patch` is given: the edits go on from where they were saved, and the
status line says so. *File > Open patch...* opens the set with another
patch in place of the edits there, and *File > Open without its patch* (or
`--no-patch` on the command line) opens the ROMs alone; the patch's file
stays as it is.

The windows dock into the editor's: drag a window's tab to another place,
or out to float it; *Windows > Reset layout* puts them back. With
`--saves DIR` it remembers the layout there. `--open B:CODE[:WxH[c]]`
opens tiles at the start: the bank's number in the Tiles list, the first
tile's code in hex, the block's size, and `c` if its tiles go down columns.
`--timeline FILE` loads a timeline, and `--at N` stops it at frame N.

`--ui-script FILE` drives the editor from a text file of input, as a person
would give it, then quits: for tests, and for trying the editor out without
anyone at it (`SDL_VIDEO_DRIVER=offscreen` runs it with no screen). One
command a line, `#` starts a comment, coordinates are the window's pixels
as in its screenshots:

| Command | |
|---------|--|
| `wait N` | let N frames pass |
| `move X Y` | the mouse goes to X Y |
| `click X Y [right] [double]` | click there |
| `drag X1 Y1 X2 Y2 [right] [steps N]` | press at the first point, move to the second over N frames (10), let go |
| `press X Y [right]`, `release X Y [right]` | the button down (or up) there: with `move` and `wait` between, a drag that goes on while screenshots are taken |
| `key NAME [ctrl] [shift] [alt]` | press a key and let go (SDL's names: `A`, `Return`, `F5`, `Left`, `PageUp`...) |
| `hold NAME FRAMES` | hold a key: the game gets it too, once the game was clicked |
| `text "STRING"` | type |
| `wheel DY [X Y]` | scroll, at X Y |
| `screenshot FILE` | the window as a PNG, once the frame is drawn |
| `windows FILE` | each window's name, position and size, as text |
| `place NAME X Y [W H]` | take a window out of the dock, move (and size) it, and bring it to the front |
| `echo WORDS` | print |
| `quit` | stop before the end |

Each command is printed as it starts, with its line.

![tadedit with Blood Bros.' sprite tiles: a 2x2 sprite open in the editor](images/tadedit.png)

The screenshots show a demo set drawn for this project
(`tests/editor_demo_set.cpp`) running on the Blood Bros. board, not the
games' own graphics. `scripts/editor-screenshots.sh` takes them again.

## Windows

| Window | |
|--------|--|
| Game | The game, running, in a white frame with a dark margin around it (20% of the picture's width at the sides, 10% of its height above and below), where marks and boxes off the picture show. Click it to give it the keyboard (the same keys as `tadrecomp`). Gamepads play it too, with `tadrecomp`'s buttons (the D-pad or left stick, A, B and X, Back for a coin, Start); the status line counts them, and its tooltip names them. With `--settings FILE` it reads that `settings.ini`'s `[gamepad1]` to `[gamepad6]` and `[controllers]`. On trackball sets (Cabal), the right stick rolls the trackball, and *Mouse as trackball* gives it the mouse: the mouse rolls it, the left and right buttons are fire 1 and 2, and Esc (or leaving the window) lets the mouse go. *Lock* keeps Game on the frame it shows: while it's on (*Locked*), a row picked in a list (Flow, the Scenes list, the Enemies tab) doesn't take Game to its frame, so you can look through the lists without losing your place; the timeline and the *go* buttons and links still move it. With *Sprite boxes*, each sprite on screen is outlined. Click a sprite to open its tiles in the editor; Ctrl+click adds it to the sprite group (see PNG in and out). On Blood Bros., a click on an enemy or an object goes to it in the Scenes window instead (its step in the Enemies tab, its record in the Objects tab); its sprite is in the right-click menu. Right-click for a menu of everything under the mouse, front to back: the sprites behind the one on top and, on Blood Bros., the enemy or object there and the scene layout's objects and marks; pick one there. *Layers* hides layers of the picture; right-click one to see it alone. On Blood Bros., *Hit boxes* and *Scene layout* (see below), *HUD* (the HUD's parts as boxes to drag; see HUD), *Texts* (the texts on screen as boxes to drag; see Texts), and *Can't be hit*: players 1 and 2 blink as just after they come back and nothing hits them, so a scene can be played through; the timeline keeps it (it saves it as `shield`) and runs again with it. *Difficulty* is the board's DIP switch for it; *Game > DIP switches* has them all (each choice in its menu, the default marked, and *All as by default*). The game runs again from reset with them (on Blood Bros. the difficulty sets the rank each scene begins with, and the enemy scripts' branches on the rank go another way), and the timeline keeps them: it saves them when they aren't the defaults (`dips 2fff`, hex, with the settings changed after a `#`). F5 (or P, while the game has the keys) pauses, F6 steps a frame, F3 goes back to reset. The speed button beside *Reset* (and *Game > Speed*, F9, Shift+F9 back) runs 2, 4 or 8 frames for each one shown; the timeline keeps every frame, and a pause or a step stops it. While the game has the keys (the toolbar says *keys go to the game*), the arrows, Space and Alt are its controls only, and Ctrl+Z (Left Ctrl and Z both fire) doesn't undo: the status line says so; click another window first. In a narrow window the toolbar's rows wrap. |
| Tiles | Every tile of a bank (text, background, foreground, sprites; each board has its own), in the colour you choose. Click a tile to open it. *W* and *H* open a block of several tiles as one picture. *Down columns* numbers the block's tiles down each column, as Blood Bros.' sprites do. *Sheet PNG out* and *in* take the bank, or tiles *From* on (*Count* of them), as one picture, in cells of *W* x *H*. *Font* picks one of the text bank's fonts for it (Blood Bros.: 8 x 8, bold, 16 x 16, 32 x 32, the words): its tiles, a letter a cell, and a click opens a whole letter. |
| Editor | The open tiles as one picture. Pencil, fill and picker tools: the left button uses one pen and the right button the other; X swaps them. It also has flip, copy/paste and clear, and PNG out and in. With the game paused, an edit shows on it at once: the frame on screen runs again with the new tiles, no step needed. |
| Palette | The palette as the game has it at this moment. Click a colour of the bank you're on to draw in it. *Save* and *Load* write it out and read it back into the ROMs (see Colours). |
| Tilemaps | A tilemap in video RAM, drawn whole. *Pick* opens a cell's tile; *Paint* puts the open tile into cells. On Blood Bros., paint goes into the scene's map in the program ROM too (see below). *Trace sources* finds where each cell's word came from in the program ROM, on Cabal, Toki and Blood Bros., and paint can go there (see below). |
| Sprites | The sprites on screen, as the board's sprite list has them. Ctrl+click groups several (a character), *Add touching* groups those around them, and *PNG out* and *in* take the group as one picture. On Blood Bros., *Enemy* is the type of the enemy a sprite is part of (hover it for its slot and the script step that sent it in). |
| Timeline | The game since reset, frame by frame, with a lane for each control. See below. |
| Lists | In the Scenes, Enemies, Objects and Sprites lists, Up and Down pick the row before or after (Shift+Up and Shift+Down grow a run picked, where Shift+click does), Home and End the first and last, while the list's window has the keyboard. A scene picked this way shows on the game where the timeline plays it (or a new game is all the timeline holds), else only in the tabs. |
| Scenes | Blood Bros. only: the game's scenes, where new games begin, and each scene's enemy script and objects. See below. |
| Database | Blood Bros. only: what each level brings, found by playing it, with each thing moving as it does in the game. See below. |
| Flow | Blood Bros. only: what the game runs through, the attract mode, a game scene by scene and its end, with their fades and numbers; and the attract mode's demos, recording new ones (Windows menu). See below. |
| High scores | Blood Bros. only: the high score table the game begins with (Windows menu). See below. |
| Players | Blood Bros. only: which character each player plays, and in which colour (Windows menu). See below. |
| Fades | Blood Bros. only: the game's fades of the palette, in and out (Windows menu). See below. |
| Debug | Blood Bros. only: the debug tools the game's code keeps but never runs, patched in or out (Windows menu). See below. |
| Texts | Blood Bros. only: every string the program prints, typed over in place; see below. |
| HUD | Blood Bros. only: the HUD's parts (the scores, lives, dynamite, the enemy gauge, the credits), moved by row and column or dragged; see below. |
| Frames | Blood Bros. only: the sprite frames, piece by piece, and the animation lists that step through them; see below. |
| Sounds | Blood Bros. only: every sound the sound program has, which of them the game asks for, and the OKI's samples; each plays and goes out as a WAV. See below. |
| Memory | The main CPU's work RAM as the game has it now, 16 bytes a row (Windows menu). The places the editor knows are tinted; hover over a byte for its name and what it's for, or pick one from the list. Click a byte and type a value: see *RAM edits* below. |

Ctrl+Z / Ctrl+Y undo and redo; Ctrl+S saves the patch. Quitting with edits
not saved asks first.

A number of the program ROM (in the Scenes and Enemy windows): drag it to
change it, or click it and type. Each drag, or what you type, is one undo
step. One that isn't as the dump has it is tinted: its tooltip says what
the dump has, and a right-click puts that back. An edit shows on screen at
once, paused or running: the timeline runs again from the first frame that
reads the number (for an enemy's type or wait, where the script gets to
that step; for its X and Y, where it gets to any step with the same
moves). A long run (from reset, after a DIP switch or *Can't be hit*, or
from a scene thousands of frames back) goes on a part each frame, so the
editor never stops: until the game is back at the frame, Game keeps the
last picture with a bar over it, *Running the game again: frame N of M*,
and a new edit (or a click on the timeline) starts it again from there.
While you drag a number, a run under way ends first and the next one takes
the number as it is then, so the picture follows the drag.

![tadedit with the foreground tiles: a 6x2 block, a stone platform, open in the editor](images/tadedit-tiles.png)

## Timeline

![the timeline: the playing phase, pictures at the keyframes, and presses on the stick and fire lanes](images/tadedit-timeline.png)

The game always runs on the timeline. At its end, what you play is
recorded; before its end, the game plays the timeline back, and the keys
do nothing (the Game window says so), unless nothing more was played to
its end: after F3 with no coin or button on the timeline, say, the first
key pressed records from there. Going to a frame loads a save state from before it and runs
the frames in between with their inputs, so the game comes out the same
every time. The timeline keeps those states every 60 frames; they are
only there to go back quickly, not keyframes, and the timeline doesn't
show them (hover over the frame number to see how many there are).

- **Ruler.** Click or drag on it to go to a frame. The red line is *now*:
  the frames left of it have run, and the picture is the last of them.
  `,` and `.` step a frame back and on, Page Up and Page Down go to the
  keyframe before and after, and Home and End go to the start and the end.
  With the lanes scrolled down, the ruler stays at their top.
- **Phase.** On Blood Bros., the parts of the game as its RAM tells them:
  *TAD logo*, *title*, *high scores*, each *demo* scene, then each scene
  played (*1-1*, *1-2*, ...) and the *ending*. A thin red strip along a
  scene shows the enemies left of its gauge, and a tick at its top each
  enemy the scene's script sent in (hover: which; click: show its step). On the other games, what the
  controls say: the *attract mode* with its demo until the first coin,
  then a *credit*, and *playing* from the first start after it.
- **Keys.** A keyframe is where a part of the game begins (Blood Bros.) or
  where a control changes: a coin drops, a button goes down or up. Each one
  has a picture of the game there, taken when the game ran through it.
  Hover over a picture to see what changed; click it to go there.
- **Lanes.** One for each control: player 1's, and the other players' when
  *Player 2* is ticked or they're used (with four or six players, Blood
  Bros.' native mode, the box is *Players 2-4* or *Players 2-6* and shows
  theirs too). Click an empty spot to hold that control for *New press*
  frames. Drag a press to move it, or drag its right end to make it longer
  or shorter. Right-click a press to take it away. The game runs again
  from the change.
- **Enemies** (Blood Bros.). Under the lanes, a row of how many enemies
  were in, frame by frame; click it, or its arrow, to open or close a row
  for each enemy in view, from the frame it came in to the frame it went
  (or became something else). A bar is coloured by the enemy's type and
  has the type in it; the label has the type and its slot. Hover over a
  bar for its frames, how long it was in and the step of the scene's
  enemy script that sent it; click it to go to where it came in and pick
  that step in the Enemies tab. A bar still open at its right end (paler)
  is an enemy still in as far as the game has run. A bar shows how it
  went: a white tick where it was hit, a red cross where it was shot down
  (the kill count at 085c22 went up as it took a dying move, 16, 1b or
  1c) and paler after it, as it dies; one with no cross left. Where the
  trace of a scene (the Enemy window's) saw it fire, a yellow triangle
  marks each shot and a blue square each thing it left. Right-click a row
  to hide it, with the others its step sent in (or, sent by no step, the
  others of its type), or all the others; right-click the enemies row to
  show them all again. Their sprites go from the Game too: a row hidden
  hides its enemies' sprites, and *Hide all the others* leaves no sprite
  on the Game but those of the row kept (the players' and the objects'
  gone as well), till *Show all*. Only the picture changes: the game runs
  the same. The enemy picked (a row clicked, a step in the Enemies tab, its
  mark on the Game) is drawn bold on the Game: its mark big and yellow, a
  thick line back to where it came in, a yellow box round its picture and
  its hit box thick, each with a dark edge. Only the frames run since the
  last edit are known: run on to see the rest.
- **Record from here** throws away the inputs after now: play on and
  you're recording. It asks first: the timeline's edits have no undo yet.
- **Save** and **Load** write and read the inputs as a `.tadtimeline` text
  file: `length N`, then lines like `press p1_b1 120 6` (a lane, the first
  frame, and how many frames it's held), the RAM edits, `poke 971
  8086d 14` (the frame, the address and the value, in hex), and on
  trackball sets the rolls, `roll 1 300 7 -2` (the player, the frame, and
  how far the trackball moved across and down in it).

**RAM edits.** A byte of work RAM typed in (in the Memory window, or on an
If step's row) is written as the game gets to the frame on screen, each
time it runs there, and the game runs on with it: the frames after run
again. The timeline keeps it, so it's there the next time too. The value
shows orange where it's written; right-click it to take the write away.
The Memory window lists the writes on the timeline, each with its frame
(click: go there) and an *x* to take it away. They change the game as it
runs, not the ROMs.

After an edit of the program ROM, what the phase lane shows past the frame
on screen is from before the edit (hatched) until the game runs there again.
Ctrl and the mouse wheel zoom the timeline. The save states take about
70 KB each, so an hour of play holds about 250 MB.

## Blood Bros.' scenes

Blood Bros. is played on fixed screens. The player walks left and right
along the bottom, things on the screen can be shot to pieces, and enemies
come in until the gauge at the bottom is empty; then the next scene comes,
with its own maps. There are 20 scenes, *1-1* to *5-4*. The editor finds
the game's scene table and each scene's setup routine in the program ROM
(by their code, so every version of the program works), and reads the game's
RAM to tell which scene is on screen and how many enemies are left.

The **Scenes** window's first tab lists them: the enemy gauge (*Enemies*:
how many the players beat to end the scene; drag it or type), where the
players can walk, the ROM addresses of the background and foreground maps
(*kept*: the scene keeps the one before it), and the first frame each is
played on the timeline (*go* goes there). Click a scene to see it on the
game and in the other tabs: the game goes to it once its intro is over,
where the timeline plays it. Each scene begins the same way (14a32 and on
in the program): the first scene of a stage shows the stage's card, which
fades out to black; then the scene fades in from black, with its name
(*STAGE 2-1*) on it, for about three seconds; then the name goes, the
scores come and the scene's main loop runs. The game stops two frames into
that loop, once the picture shows it (it tells the loop has begun by the
rank's timers at 80062 and 8005e, which the scene's start sets and the loop
counts down). Where the timeline doesn't play the scene, a new game that
begins there is put on the timeline (a coin and start, as a player would) and runs on to
it. That throws away what was played on the timeline, so it asks first,
unless the timeline holds nothing but such a game. **Edit scene** (beside
*New games begin at*) does that for the scene picked there, whether the
timeline plays it or not, and stops the game paused there. *New games begin at* makes the
game start at any scene, so you can get to *4-4* without playing there. It
changes only where a game starts, not the ROMs, and the timeline saves it
(`start-scene N`).

**New scenes.** *Duplicate* puts a copy of the scene picked right after it,
and *Add empty scene after* a scene that looks as it does with no enemies.
The game plays it after the scene it was made from, then goes on as before
(after 5-4 too: the ending waits for the last scene). It's named after its
scene with a letter (*2-1b*, *2-1c*). A copy has the scene's setup (its
maps, its objects and what it does as it begins), its routine of each
frame, colours, rank and bosses' gauge, and an enemy script of its own:
most enemies' first move (where they come in) is its own too, so their
marks can be dragged without moving the scene's; the types that read
their moves their own way share them. An empty scene's script is a stop
and its *Enemies* 0, so it ends at once: put enemies in from the Step
library, then set *Enemies* (a boss scene's boss still comes, from its
routine of each frame). A new scene has no stage title. The game's scene
tables move to a block in the free space, with small routines that give a
new scene its original's place where the game reads a table by it; the
attract mode's demos play as they did and *New games begin at* keeps its
scene. Hiding the copy's objects or editing its script leaves the scene as
it was, but the objects' records are shared: an edit to them shows in
both. Each is one undo step.

**New levels.** The arrows move the scene picked up or down the game's
order, and *Take out* leaves it out of a game (its setup and script stay
in the ROM; a scene an attract mode demo plays can't go: take the demo out
first). *Stage card* puts a stage's card before it, or takes it away: the
card of the stage it has its look from (rank, bosses' gauge), so a stage
can begin anywhere. A scene's map address (*Maps*) opens a list: another
scene's map on that layer, or *A copy of its own* in the free space, so
painting it (Tilemaps) changes that scene alone. *Colours* the same: the
0x600 bytes its setup loads into the palette, another scene's (with its
maps, a scene looks like that one) or a copy of its own, which Palette,
*Load* then changes for it alone. New games still begin at the scene they
did, and a new game on its way to a scene goes on to it. All of it stays
in the PCB's program ROM: the scene tables in the editor's block, and the
colours through a table there that the setups' two reads of them (005554,
00572e) go through.

**Enemies.** Each scene has an enemy script in the program ROM, which the
game runs from the scene's start: send an enemy in, wait, and go on or
back by conditions (an object broken, how many enemies are left, one or
two players...). The *Enemies* tab lists every step it can get to; the
one the game runs next is green. A spawn has the enemy's type (it can
become another type the game moves with the same code; hover over a type
for the enemy's picture, once the scene's trace or the Database's scan
has seen it), the frames until
the next step (*Then wait*: the game takes fewer with two players, or few
enemies left after 1-2; to make an enemy come sooner, lower the wait of the
step before it), and X and Y, where it comes in on the picture: the first
of the moves it starts with, which a few spawns can share (*x2*): they all
move. A condition says what it tests, in words: an object broken (by its
record, as the *Objects* tab names it: click it to see the object there),
the rank (how hard the game is now, which goes up as the scene goes on and
down when a player dies), two play, how many enemies are left, the players'
dynamite, a bit of the random byte, or the frame count. Click where it goes
to see that step. On the scene on screen, under a condition, *now* shows
the RAM it tests as the game has it (hover for its name and address); type
another value there to see the script go the other way (see *RAM edits*).

**Next step** plays the game until the script runs the step it's at (the
green one) and pauses, so the script goes a step at a time: pause where an
If is next and change what it tests before it runs. *Play to the picked
step* plays on until the script gets to the step picked (or sends its
enemy in); right-click a step for *Play to here*. Beside them: the step
next and the frames till it runs. The arrows left
of the steps go from each jump to where it goes, as a disassembler draws
them: blue always, green when the condition holds; those of the step
picked or under the mouse are brighter.

Click a step to pick it, Ctrl+click to pick more, Shift+click to pick a run.
Clicking an enemy's step also opens its sprites in the sprite editor (the
group, outlined on Game) and shows it in the Enemy window: as it is on
screen if it's there, else as the trace of the scene saw it come in (traced
first if need be), else an enemy of its type.
*Hide* (or clearing a spawn's *Shown*) keeps the game waiting as it would
after the enemy, but sends it in no more; *Show* sends it in again. *Copy*
sends each enemy picked in twice: the copy comes in with it, a little to
the right, with moves of its own, so its mark can be dragged elsewhere (the
enemy's wait goes to the copy, so the steps after come as they did; the
types that read their moves their own way, about a quarter of the spawns, can't be copied yet).
Right-click a step for the same. *Hide all* and *Show all* do it to every
enemy of the scene, and *Hide others* to every enemy but those picked. None of that fits in the script where it
is, so the editor writes the script again, whole, in the program ROM's free
space (the 0xff bytes the dump ends with, from 60000 on Blood Bros.) and
points the scene at it: it runs on the PCB too, and it's one undo step. A
hidden spawn is a wait, then a jump over the spawn (`80 48`, a jump the
game's own scripts don't use), then the spawn as it was. Hidden spawns'
marks on the game are grey.

**Order and time.** The list is the script's order: the game runs it top
to bottom, each step waiting its *Then wait* frames, except where a step
jumps. *At* is where the step is in the program ROM, not a time; *Time* is
when it ran as the timeline played the scene the first time (from the
scene's start, read from where the script was at the end of each frame;
click it to go there; picking the row does too, unless Game is locked), and `-` a step that didn't run then (its condition
went the other way, or the timeline stops before it). Drag a step by its
handle (the dots on the left of its row) to another place in the list
(dropped on a row's upper half it goes before it, on its lower half after
it), or drag the steps picked with it; a click on the row only picks it.
*Up*, *Down* and *Take out* move or remove the steps picked (what went to a step
taken out goes to the step after it). The script is written again in the
new order, in the free space, the scene beginning with the step at the
top; jumps keep going to the steps they went to, wherever those went, and
a stop comes after a last step that would run on. A step nothing gets to
any more (after a stop, say) leaves the list. One undo step. Times show
again for the new order once the game runs through the scene.

**Step library** (*Step library...*, or *Windows*): what the scripts are
made of, to drag into the list: a wait, *go to* and *stop*; each kind of
If (the rank, two players, the enemies left, the players' dynamite, at
random, the frame count; with the numbers the game uses first, and the
objects of the scene on screen: when one is broken, when its bit 1 is
clear); the enemies of the scene, and of every scene by type, each with
its moves (where it comes in, how it goes) and its wait (hover over one
for the enemy's picture). Double-click one
to put it after the step picked. A new If or go to goes on to the step
after it: pick where it goes with the arrow after its target on its row,
which also changes an old one's, in place. An If's number is an input on
its row too.

**Objects.** What a scene's setup routine puts on screen as it begins: the
things that can be shot to pieces (and a few that can't), each with its
box (centre, half width and height, on the picture) and the hits it takes.
The *Objects* tab lists them. Pick them as steps are picked (Ctrl+click,
Shift+click). *Hide* (or clearing an object's *Shown*) keeps it off the
scene, *Show* puts it back; *Hide all*, *Show all* and *Hide others* (all
but those picked) are beside them, and in the right-click menu. The setup
routine reads each object's record from the program; the editor points
its call at a few instructions in the free space that step over the hidden
records, so they're never made: it runs on the PCB too, and it's one undo
step. Showing them all again puts the call back as the dump has it. Hidden
objects' rows, and their boxes in *Scene layout*, are grey.

Under the list, *When it's shot* is about the object picked: the points it
gives when it's shot to pieces (a long of its record), and each drop in the
script its hits run: on which hit (its hits times the stage of the script)
and what, picked from the game's table of drops (on bloodbroja 005ef6:
items 6 worth 1000 to 10000 points, or item 2, a gun), with the points of a
points drop beside it (they're the item routine's, so every drop and bonus
can reward of that routine changes with them; a script can also be shared
by several objects, as the tooltip says). Then, from the trace of the scene
(as for an enemy, below), the points it gave and what came from it: the
debris and the item it dropped, when, its look and its numbers.

On the Game window, **Hit boxes** draws what can hit or be hit, as the game
has it now: enemies red, objects yellow with the hits left, broken ones
grey. **Scene layout** draws the scene's objects as the ROM has them (blue)
and a mark where each enemy comes in (an arrow for those that walk in from
outside the picture, in the margin around it). While an enemy a spawn sent
in is on, its mark goes with it, with a line back to where it came in
(an outline there when all of that place's enemies are on); click it for
its step, drag it to move where it comes in. Drag a box or a mark to move it; hover over one to
see which it is. A drag is one undo step. Clicking an object opens the
Objects tab at it, and clicking a mark the Enemies tab at its step; the
object picked is drawn thick, here and among the hit boxes.

An object drawn in a tile layer (a foreground or background piece, like
1-1's saloon front: its tooltip says so) moves with its tiles, a cell (16
pixels) at a time: its cells in the scene's map go with it, so do its box
and the place its hits write their tiles, and the cells it goes over take
the place it leaves (drag it back and all is as it was). The map is the
one the game copies to video RAM as the scene begins, so this is
**PCB-compatible** like the rest; if the scene keeps an earlier scene's
map, that scene changes too.

An enemy on screen can be dragged by its picture (or its red box): press
on it and move a little, and where it comes in follows the mouse (its
spawn's X and Y, as in the Enemies tab, which opens at its step; every
spawn with the same moves too). It works paused or running, and with or
without *Hit boxes*. A click without a move goes to its step in the
Enemies tab (an object: the Objects tab). An enemy is over the blue boxes, so press on the
saloon's doorway with an enemy in it and the enemy moves; the marks are
over the enemies.

**Enemy moves** (on the Game window, by *Scene layout*) shows the enemy
picked as the trace of its scene saw it, without the game running: its
way as a green line from where it came in, pictures of it left along that
way (one every so many pixels, set by the slider beside it: *8* to *160
px apart*), each playing round and round the frames it showed there (it
stood and fired there: that, again and again), a small numbered mark
where each step of its moves began (its +30 took a value from another
place in its moves; hover for the move, its ROM place and the frame), and
a yellow ring where it is in the frame shown. The scene is traced when
it's turned on, if it hasn't been.

**The Enemy window** shows the enemy of the spawn picked (in the Enemies
tab, or its mark on the game): how it looks, playing round and round
every frame and colour it took over its life as the trace saw it (a look
held long, two seconds of it; hover for how many), when it came
in and went, and every number the game put in its slot, with where in the
program ROM that number came from. To find that, the editor runs the
scene's frames of the timeline again, interpreted, and watches each write
to the enemies' slots: a value the game had just read from the ROM (a
table, the enemy's moves, or an instruction's operand, *code*) is taken
from there. Change the number there and every enemy that reads it changes:
*Shared* says how many spawns of the scene read the same place, and a
*code* value is read by every enemy that runs that code. Each field has
the name the code gives it (hover over it for more): its type, flags,
body, colour, frame, depth, animation, position and speeds, its move and
where the move ends, the points it's worth, its box, the hits it takes,
whom it shoots at, which way it faces and what it stands on. A long the
game writes in halves (positions and speeds in pixels and fractions, the
points, places in the ROM) is one row. The points (in its body's row of
the body table) go to the player who shoots it. *Trace again* runs it
once more (after a change, say). The scene has to be on the timeline. The
trace runs the frames as the timeline plays them, *Can't be hit* and
writes to RAM too, so the enemies it sees are those the timeline sent in;
one whose moves the trace can't tell the source of is found by the step
that sent it in (the timeline notes each enemy's step as it comes). The
trace runs on a thread of its own, on a copy of the game (its ROMs as
edited, the timeline's frames from the snapshot before the scene), so the
editor goes on while it does; the window says *Tracing...* until then.

Its tabs: *Its numbers* is the table above; *What it fires and leaves*
lists what it put in the other slots over the frames traced (on Blood
Bros., the fired and thrown things and what falls): when, how many frames
after it came in (and the frames between them, for its rate of fire), what
(its table and type; hover it for where the routine that put it in was
called from), the command of its moves it was running then (the command
byte and where it is in the ROM), how long the thing lasted and the points
it gave (shot down or picked up). The window's top line says the points
the enemy itself gave, and when.
Double-click a row to go to its frame. The row picked shows the thing's
look and its own numbers with their sources, as for the enemy: its type
(a bullet's 04 is the operand at 018889 on bloodbroja, so every enemy
that fires through that code changes with it; only the types the game has
are offered), its animation, speeds, points. What an enemy fires is told
by the order of the writes: the routine that fires works on the enemy's
slot just before the new thing's.

All of these are **PCB-compatible**: the numbers change in place in the
program ROM, so the patch and *Export ROM files* carry them, and the
timeline runs again from where the scene first comes.

The game copies a scene's maps, 16 by 16 cells, from the program ROM into
video RAM when the scene begins. With *Paint into the scene's map* ticked,
cells painted in the Tilemaps window go into that map too: the frame shows
the part it covers. The scene keeps them each time it comes, in the demo
too, and the timeline runs again from where it first shows the map. This
is **PCB-compatible**: the map's words change in place, so the patch and
*Export ROM files* carry the edit in the program ROM files, ready for
EPROMs. A stroke is one undo step.

### Where a cell came from

On the 68000 games (Cabal, Toki, Blood Bros.) the Tilemaps window can say
where each cell's word came from. *Trace sources* runs the seconds before
the frame on screen again (*s back*, 20 by default), interpreted, on a copy
of the game on another thread, and keeps each cell's last write and where
in the program ROM its value was read just before: the newest read of the
same value among the last few bus accesses, a word or byte the instruction
read, or its immediate operand. Pause the game first, so the frame traced
is the one on screen.

A mark in each cell's corner says what was found: green, a word read from
the ROM (a map, or a table of blocks); blue, an instruction's operand; red,
worked out (the value isn't one the ROM had just given); none, the cell
wasn't written in those frames. Hovering a cell names the frame and the
ROM address, and outlines the other cells that took the same word: one
cell alone is a map; many, a block in a table that each of them uses.

With *Paint into the ROM a cell came from* ticked, painting a cell whose
word was read from the ROM writes the new word there (if the ROM still
holds the traced word), and the timeline runs again from the first frame
that wrote it: every cell that took that word changes with it. This is
**PCB-compatible**: the word changes in place, so the patch and *Export
ROM files* carry it. On Blood Bros. the trace of a scene finds its map
(2-3's background: its 256 cells from 049a00-049bfe, the map the Scenes
list gives); on the other games it is how their stage data is found, on
your own dumps.

## The database

The Database window (a tab beside the Editor and the Scenes) lists what
the game's levels bring. The scenes' objects are there from the start,
read from the program; what comes and goes is found by playing them.
*Scan* plays every scene
from its start till it's cleared, in a game of its own on another thread,
with the ROMs as edited so far. The headless program's agent plays it
(`--agent`, see [the recompiler's page](recompiler.md)): a coin, start,
then it aims at the nearest enemy, fires and throws dynamite. Every enemy
dies of one hit, once its hits have been written down, bosses too;
nothing hits player 1, and it keeps its lives. The scan watches the RAM tables the game keeps
its things in and writes down each type that comes. It takes about two
minutes where the program runs interpreted; *Stop* ends it.

*By level* puts each level under a header of its own; *All* lists
everything once. Each level has a table for each kind:

| Kind | What it is |
|------|-----------|
| Enemies | In the enemy table, with hits to take and points to give. |
| NPCs | In the enemy table, but shots don't take them down (no hits, or 99 and more) or they give no points: people and animals (the horses, the carts...). |
| Items | What falls, from the falling things' table, with the enemies nearest where it came in. |
| Weapons | The players' shots, with the damage they do, and what enemies fire and throw, with which enemies sent it. |
| Objects | What each scene's setup puts on screen (the buildings, the barrels...), read from the program, each whole and in each state its hits leave it in, then falling as the scene's code makes it. Ones of a scene that are the same are one row. |
| Effects | With *Effects* ticked: what the enemy table holds that has no box to hit (smoke, blasts). |

*Look* is the thing as the game draws it: its animation, as it moved the
longest time it came before it was first hit, plays round and round, in
the colours it had. Edit its tiles and it shows the edit. *Came* is how
many times it came in the level, in which scenes, and how many of those
the scene's enemy script sent; *Hits*, *Points* and *Box* are as its
slot had them. *PNG out* and *in* take its first frame as one picture,
as the Sprites window's do, in the colours the *Look* has.

The objects aren't played for but read from the program, as the game's
code has them, so nothing else on screen comes with them (no crosshair,
no score). A scene's setup routine copies a map of 16 x 16 cells into the
background and one into the foreground (a scene that copies none into a
layer keeps the scene before's), then loads its objects' records, one
object each:

- A tile object is part of one of those maps: the setup writes none of
  its cells, the map has it whole. Its record points to a script of
  tiles, a step a hit, each step rewriting cells of that one layer (and
  giving points, debris, a new box). Its row shows its whole area of its
  layer, the cells its steps write and its box, never cut to the cells a
  step changes: as set up, then as each step leaves it. The background
  under a foreground building is whole in its map, so nothing is missing
  when the building breaks; a foreground cell is see-through where its
  pens are.
- A sprite object is a frame, drawn as the game draws it (its first
  sprite on top); from type 2 on its script gives it the next frame a
  hit. Type 1 is only drawn: a railing, a post, a sign, its own object
  in the game, so its own row. The game sets it up as broken already,
  so no shot or bullet hits it; it changes only as it falls.

Some of them fall. Each scene's routine of each frame holds blocks that
run once, when an object of theirs is shot to pieces or when the scene's
enemies are all beaten. A block starts things sinking, each as its own
record in the program says:

- a sprite object goes down by a speed a frame till a line, shaking
  sideways every 4 frames; then its record gives it the next frame,
  line and depth, or moves it, till it goes;
- a building in the foreground sinks with the whole layer (its scroll),
  shaking as well, its rows going to nothing from the bottom up as it
  goes down; first it can put tiles of its own in its place;
- and a block can run more steps of another object's script, clear the
  cells of one, or take objects away.

*Falls* says what goes with what: for the object that starts a block,
*yes*, or *with* how many go with it (its tip lists their records); for
the others, *with* the record of the one that starts it.

The colours are the scene's, as its setup loads them into the palette.
With *Play* ticked a *Look* plays, round and round: its states, a while
each, then its fall as the game's frames run it, with what goes with it,
the sprites drawn from the far depth to the near one as the game sorts
them (a railing in front of the sign it stands on). *GIF out...* writes
that as an animated GIF, at the game's 60 frames a second. The slider
under a *Look* goes through the states (with *Play* off, it shows the
one picked); *PNG out* and *in*
take the state picked as one picture, and a pixel read back goes to the
tile that shows it. *Type* is the record's type, with the layer its
cells are in; *Hits* and *Box* are as its record has them.

The kinds are worked out from what was seen, so the scan names them, not
the game: a thing the scan never met isn't there, and a scan that played
differently may count differently. A scene cleared quickly can leave out
what comes late in it.

### Not met in play

Last, under its own header, *Not met in play* lists what the program has
that a scan doesn't meet, read from the program as it is now:

| | |
|--|--|
| Bull | type 2f, a bull walking along the ground that shots pass by. No scene's script sends it. |
| Keg | type 1c, thrown by the 5-4 boss in its state 5 (4 of the 16 it picks from at random). In play, but the scan's one-hit boss goes down before it throws one. |
| Bullet list | a copy of type 1f's bullet list that nothing points to. |
| Title string | the 32 characters the dead coin count screen prints, as the ROM has them (`_` where a byte is 0xff): half erased in the dumps, every other one left. |

After its scenes, a scan plays a scene again for each of the first two,
with the program changed for that play alone and put back after: 1-1
with its first enemy 1d sent as 2f, and 5-4 with the boss's 16 states
all 5 and its hits left to it. Their *Look* is what it showed, as the
tables' are; the others show what they are and where.

### Bonus cans

Last in each level, *Bonus cans* lists the cans its scenes put in as they
begin (type 38), read from the program, and lets you edit them. Gunshots
kick a can about (dynamite does nothing to it); every seventh kick it
gives its *First reward*, the first time, and its *Later reward* each
time after. A reward is an item that falls, or a points tag; each shows
its picture, in the list too. The game's table has one can a scene (1-3
and 2-3 have none); here a scene can have up to 8:

| Column | |
|--------|--|
| *Look* | the can, in its scene's colours |
| *Scene* | the scene it's in: any of the level's (a scene added as a copy has its source's cans, so only the source is listed) |
| *X*, *Y* | where it comes in: x across the screen (0-255), y down it, on the ground |
| *Depth* | its place among the sprites: the higher, the nearer. The game's own have it about their y |
| *First reward*, *Later reward* | any of the game's 12: an item (1-5), or 1000 to 70000 points |
| *Take out* | the can goes |

*Add a can* puts one like the level's last a little to the side, in its
scene, or in the next scene that has room. Each change is written at
once, as one edit to undo.

A scene's first can stays in the game's table (where its record has
none, the record's type alone is set to 00 and the rest kept), the
others go in a block of the editor's in the free space ("TADCAN"): the
scene's setup calls it in place of the game's placer, it calls the
placer, then puts in the scene's others, each in a free enemy slot, as
the placer does. With the game's cans as they were, the block goes and
the call is the game's again.

## The game's flow

Blood Bros. shows its attract mode until a coin goes in: a loop of
screens, the last one a demo. A game then runs through its scenes, and
after the last its ending. The **Flow** window (Windows menu) has all of
it: *Sequence* lists the steps, *Demos* the attract mode's demos.

**Sequence.** Three parts, each a row that opens on its steps:

- *Attract*: the attract mode's screens (below).
- *Game*: the title fading out as a start button is pressed; each scene,
  a row that opens on its own steps; the *Name entry* and *Game over*.
  A scene's steps, as the game runs them:
  1. *Stage N's card*, where a stage begins, in a game: the stage's title
     on a picture of its own, with its sound. It fades in, stays (60
     frames, or until a button), and fades out.
  2. *Fades in*: the scene's picture, as its sound plays.
  3. *Play*: until the enemy gauge is empty.
  4. *Boss*, in a stage's last scene: the boss comes with its music and a
     gauge of its own (one for each stage, another at the top difficulty level).
  5. *Cheer*: what's left of the enemies goes, two sounds, and the players
     cheer (7 pictures, 24 frames each; 48 in 5-4). A boss beaten (but
     5-4's) has a sound of its own and a cheer of 32 frames a picture,
     and the scene ends there.
  6. *Walk off*: they walk off the picture; the scene ends as they're out.
  7. *Fades out*: then the next scene, or after 5-4 the end of the game.
- *End game*: the ending's music, then six pictures, each with its text:
  the treasure cave, a close-up, the brothers on horseback, riding into
  the sunset, the staff, THE END. Each fades in, stays and fades out; no
  button cuts them. The last waits for a name entry still going. The
  first three have three maps each, by who finished the game: both
  players, player 1 alone, or player 2 alone (player 1 dropped out of a
  two-player game). Pick one of the ending's steps, and *See it on Game*
  has a button for each: a new game at the last scene (asked first if
  the timeline holds more than a new game), cleared as its play begins
  with those players in (the game's flags written into the RAM there, a
  timeline write), plays on into that ending. A new game at any scene
  takes those writes away again.

*Fade in* and *Fade out* show each step's fades (through grey or not, how
many frames at most; *cut*: at once). A fade's button changes that call's
fade alone (a fade of its own, marked `*`); *As the routine fades* gives
it back the one the Fades window sets for all. *Frames* adds what's fixed:
the frames a step stays and its fades, as their routines count them (a
busy game can be slower: the ending's fades take about twice as long);
*as played* where the players decide. A scene's row adds up its steps.

Drag an attract screen to another place in the loop (as *Up* and *Down*
do), or a scene to another place in the game (as the Scenes window's
arrows do: the game plays the scenes in that order, one undo step); a line
shows where it goes, before the row it's dropped on or after it (its lower
half). The start, the players out and the ending are the program's own
order and stay as they are.

Pick a row and Game goes where it shows on the timeline (unless Game is
locked): an attract screen where its part of the timeline begins, its
fade in done (the *Notice*, which shows nothing as the game has it, where
the next screen begins); a scene's row where its play begins; a step of a
scene by the fades as the timeline ran them (the card once it has faded
in, *Fades in* halfway through, *Fades out* halfway through), *Play* where
the play begins, and *Cheer* and *Walk off* from where the enemy gauge
emptied. A scene the timeline doesn't play: as the Scenes list's pick, a
new game there (asked first). A step it doesn't get to (the scene not
cleared on it, an attract screen not reached): a message says so, and
Game stays.

Pick a step for its numbers under the list, each changed in place in the
program ROM: how long a card or a picture of the ending stays, the
cheer's frames a picture, a boss's gauge, the clock of the name entry, and
the sounds (*Play* plays one). Some are shared: the card's are every
stage's, the cheer's every scene's (both players' code: all its places
change). The timeline runs again from where the change shows.

**Name entry.** A player out of the game whose score beats the table's
last gives it a name while the game goes on, at the top where the score
was: left and right go through the letters (A-Z, `.`, `!`, back and a
space), a button takes one, the player's start ends it. Its clock begins at 60 and goes down 1
every 64 frames, 8 times faster once nothing has been touched for 7 of
its counts; at 0 the name ends as it is. The score goes into the table in
its place. In the ending, the players still in the game give theirs.

**Demos.** A demo isn't played by the program: it plays back controls
recorded on the PCB, both players' (each change of the inputs and how
many frames it lasted, until an input of `ffff`). The game sets it up the
same way each time: two players with 3 lives each, the random numbers
from the same seed, and the difficulty forced, whatever the DIP switches
say (they are back when it ends). The game's four play 1-1, 2-3, 3-2 and
2-4, one per round of the attract mode, at *Very hard*: the difficulty
byte the game keeps (`8000c`) is 00 Easy, 14 Normal, 28 Hard and 3c Very
hard, the offset of a row of the rank table (which the DIP switches set
through the table at `4c92`). That byte is where a game begins: it goes
up a step each time a timer runs out (to Hard's anywhere, to Very hard's
from 2-2 on) and down a step at each death, so a long game gets to the
top level on any setting.

The list shows each demo's scene, difficulty, length and data. *Up* and
*Down* change the order, *Delete* takes one out (the game's data stays in
the program ROM), and each one's *Difficulty* can be changed. The game
then picks them through a table in the free space, with a small routine
that sets each one's difficulty; adding a scene before a demo's keeps it
on its scene. Each change is one undo step.

**Recording a demo.** The game has its own recorder, left in the program
with nothing calling it (`12d80`): it keeps the controls, as the demos
have them, while a demo plays. Pick a scene and a difficulty and press
*Record*: the game starts again from reset and goes straight to a demo of
that scene (as at the end of an attract screen, so it plays back the same
way), the recorder in the playback's place, keeping the data in work RAM
the game doesn't use. Play it on Game once the scene fades in (the
controls of both players count). *Stop and add* adds it at the end of the
list with the controls up to the frame on Game (go back on the timeline
to leave the end out); *Cancel* doesn't. The timeline you had comes back
either way. The recorder has room for about 3500 changes of the inputs:
when it's full, the demo is added there. A demo plays what was recorded:
if its scene changes after, the players do the same things, which may no
longer fit.

**The attract mode's screens.** Under *Attract* in the sequence, in
their order: *High scores*, *Notice*, *TAD logo*, *Title* and *Demo* (the
next demo of the list each time).
Move them, *Duplicate* one (two *Demo* screens: two demos in a row),
*Delete* one or add one back; *As the game has them* puts them back.

Each screen fades in from black and out to it: the *Fade in* and *Fade
out* columns show how (through grey or not, and how many frames at most;
*cut*: at once). A fade's button changes that screen's alone (a fade of
its own, marked `*`); *As the routine fades* gives it back the one the
Fades window sets for all.

The *Notice* screen shows nothing as the game has it: its two parts are
cut off. They are rows of their own under it, *Hide* ticked; untick it to
turn one on. Each fades in on its own; they fade out with the Notice.

- *Scene select*: hold up, right and both buttons of player 1 as the
  screen begins. The coin counts come up (power on time, income, starts,
  joins and continues for one and two players, the DIP switches) with
  "Scene ?": tap button 1 for the next scene and button 2 for the one
  before (counted from 1), still holding a direction. Let go of all to
  leave; the next game begins at that scene. *Scene select's controls*
  (under the list, opened) changes what's held (any controls of either player,
  nothing else held with them) and which of player 1's buttons or
  directions go to the next scene and back.
- *FBI notice*: the FBI's "Winners don't use drugs".

## High scores

The **High scores** window (Windows menu) has the table Blood Bros.
begins with at power on: 20 scores, each with a name of 3 letters and how
far it got (a scene, or *ALL* past the last). A game's scores come into
it in their place until the power goes off. Change a name (A-Z, 0-9, `.`,
`!`, `-` or a space), a score (8 digits at most) or an area; the best is
also the HI score at the top before the first game, and it changes with
it. The game needs them best first: *Sort* puts them in order. *As the
game has it* puts the table back.

## Players

The **Players** window (Windows menu) has how each player of Blood Bros.
looks. Each plays a character's animations (standing, walking, firing,
dodging, falling, cheering, walking off), in a sprite colour; the game
gives each its own, player 1 in colour 1 and player 2 in colour 2. Pick
either character for either player (both can play the same one) and any
of the 16 colours; the picture shows its first frame as it would look, in
the colours the first scene's setup loads (not the palette as the game has
it now, which fades).
*As the game has it* puts both back.

This is **PCB-compatible**: each player's code is a copy of its own that
names its own animation lists, and the two sets of lists hold the same
animations in the same order, so a player plays the other's character
with its pointers moved to the other's lists, in place; the colour is an
operand of its setup. The patch and *Export ROM files* carry it. The
crosshairs, the shots and the ending's pictures stay each player's own.

With four or six players (*File, Players*, native mode) the window lists
players 3 to 6 too, each under its side (player 1's or player 2's), with
a character and one of six colours: blue, red, green, yellow, magenta,
cyan. A colour takes the character's own pens and moves their red, green
and blue around, so the cowboy in red is as bright as the Indian; the
crosshair takes it too, and so does the player's number on the HUD.
*Custom* gives the player a colour of its own: *Red Green Blue*, 0 to 15
each as the hardware has them, says how much of each the brightest pens
get (each pen keeps its shade: a channel at 0 is as dark as the pen's
dimmest, at 15 as bright as its brightest; the six colours are the ones
with each 0 or 15). The picture follows the sliders, and the game takes
the colour once they're let go. The number on the HUD takes the nearest
of the six, or grey for a grey: the text layer has no palette to spare.
The
picture shows the player in its colour, as the game makes it, and its
crosshair beside it, blinking between its two frames as in the game. The
crosshair is its side's (player 1's side has one shape, player 2's
another), whatever the character. The game has two characters, the
cowboy (player 1's) and the Indian (player 2's), so *Character* offers
those two.
Players 1 and 2 keep the 16 colours as above. Each pair past the first
runs a copy of the players' code of its own, with its players'
characters, so players 3 to 6 can be either, whatever players 1 and 2
are. *As the game has it* gives the game's: 3 a green cowboy, 4 a yellow
Indian, 5 a magenta cowboy, 6 a cyan Indian, and the same program as
*Players* made.

## Debug tools

Blood Bros.' program keeps tools its makers tested the game with, which
the game as sold never runs. The **Debug** window (Windows menu) patches
each one in with a tick, and takes it out again: the patch is stubs in
the free space at the end of the program ROM, each called in place of
one of the game's calls (it makes that call first), so with none of the
tools' controls held the game plays as it did. Off puts the game's bytes
back. Each tool has its controls under it.

| Tool | |
|---|---|
| Rank line | A line at the bottom of the screen in play: the difficulty, the scene, how many times a player came back, the frames to the next step of difficulty, the seconds a step of rank takes, and the rank. Always on. |
| Sprite viewer | Player 1 holds Start, both buttons and up in play: the scene's background with a sprite frame by its number (player 1's buttons go through them) and an animation (player 2's), with their pieces and numbers on the text layer. |
| Animation sandbox | The same with down: the scene with player 1 playing and its own moving parts, but none of its enemies. Player 2 puts animations in the enemies' places and changes the one picked. |
| Pause and frame step | The routine each frame waits in pauses on player 1's Start and runs a step of frames (8 at first) on player 2's, while there are no credits. It's live code, behind a flag only a button code at the power-on DIP switch screen sets: hold a button at power on, then P1 Up, Down, Right, Left, B1, B2, B1, B1 + B2. The patch skips the flag. |
| Scene 1-4's old routine | An older routine of each frame for scene 1-4 that nothing calls: it breaks three of its objects, which drop pieces. The scene as it is has one of them, the tall bush, which falls at once. The patch runs it before the scene's own routine. |

The viewer and the sandbox load the scene being played, and both Starts
held leave them for a new one-player game at that scene, with no score
(they clear every object, so the game played can't go on). *Go in* and
*Leave* hold those controls on the timeline for 10 frames from the frame
on screen and play on. The pause takes the Starts first: turn it off to
go in and out.

## Fades

Blood Bros. fades its palette in from black and out to it with four
routines: the game's (between scenes, at game over...) and the attract
mode's own pair. Whatever fades calls one once a frame until it's over.
A step moves each channel of each colour 1 nearer (4 bits a channel: 15
steps at most). As the game has them, they go through grey first: in,
from black to grey (each colour as bright as its brightest channel) then
to the colours; out, from the colours to grey then to black.

The **Fades** window (Windows menu) has each routine, where it's called
from, and how it fades: *Through grey* or not, a step of each part every
1, 2, 4, 8 or 16 frames, or *Cut* (no fade: the colours, or black, at
once). Under each, a strip of the colours on Game fades as it would.
*As the game has it* puts one back. A changed routine jumps to a copy of
itself in the free space that fades as asked; a call with a fade of its
own (Flow, Sequence) calls a copy of its own.

## Sounds

Blood Bros.' sound program (Seibu's driver, on the Z80) keeps a table of
its sounds: each has a code, a kind (music, an effect on the FM chip, or
an effect from the OKI's samples), how many channels it takes and its
priority. The Sounds window lists that table, read from the sound ROM.

*The game asks for it* comes from the program ROM: every place the 68000
sends a sound code, found by the instruction that queues one. A code
asked for nowhere is marked *never*: a sound in the ROM the game doesn't
play. *Only those the game never asks for* lists those alone.

*Play* runs the sound program on its own, apart from the game, and sends
it the code as the 68000 would; the game is muted while it plays. *WAV
out* writes it as a mono file at the sound chips' rate, with the silence
before it cut: an effect ends a second and a half after its last sound;
music, which loops, runs as long as *Music's length in a WAV* says.

*Samples* lists the OKI's sample ROM, phrase by phrase, as its table has
them; each plays and goes out as a WAV on its own.

## Texts

The Texts window lists the strings the program prints with its text
printer, each found by the call that prints it: its address, where on the
screen it goes (the text layer's row and column; some go on from where the
text before ended), the text, and its bytes of the room it has. *Find*
keeps the rows that have what you type, as the ROM has them now.

Type over a text and press Enter to write it into the program ROM (Esc,
or clicking away, leaves it as it was); the game runs again with it. A
colour byte is `{0}` to `{f}` and colours what comes after it, and any
other byte goes by its code in two hex digits (`{a1}`: the bold font's
`!`; `{7b}` is a brace). Only ASCII letters: the fonts have no others.
Under the list, the text picked as the game prints it, in its colours, as
you type.

A shorter text ends sooner where it is. A longer one moves into the free
space when the program points at it with a long (*+* by its bytes): each
pointer changes to the copy. One the program points at from the pc, or
picks from a table by its place, can't grow past its room; the window
says so.

A text the program puts in place itself (its call loads where it goes
into a1 with a long) can move: under the preview, type its *Row, column*
(the top left character's; 32 columns, 32 rows) and press *Move*, or turn
on *Texts* on Game and drag its box. A box is shown for each such text on
screen at that frame, over as many rows as it takes; let go, and the
program puts it there from then on, and the game runs again with it.
Texts printed from the same long move together, and the room checked is
the longest one's. One that goes on from where the text before it ended,
or whose place the program works out another way, can't move; the window
says which.

## HUD

The HUD window lists the parts of the HUD the program draws on the text
layer: the best score, each player's score, lives and dynamite, the enemy
gauge and the credits (on the title and attract screens). Each has the
row and column of its top left character (32 columns; rows 2 to 29 are on
screen) and its size. Type a row or column and press Enter, or use - and
+; or drag a part's box on the picture of the screen under the list, or
on Game with *HUD* on. Let go, and the program draws the part there from
then on: the game runs again with it. A part can't go off screen or over
another; the window says why.

A move changes every place the program keeps the part's cells: its
routine's addresses, where the lives are kept over a screen and put back,
where name entry blanks the dynamite, where the gauge is blanked before it
is drawn. The attract screens show the top line as the last game left it:
a score moved along row 2 moves in the picture of it the game starts with.
The first time TOP, 1UP or 2UP leaves row 2, the editor puts copies of the
code that keeps the top line and puts it back in the program's free room,
and they keep and put back each of the three where it is; so a moved score
shows on the title and attract screens too.
Hover a part's name for its routine and places.

With four or six players (native mode), TOP, 1UP and 2UP aren't in the list
(the game doesn't draw them): each player's block (1P to 6P, its number and
score) and players 3 to 6's lives and dynamite are, and move like the rest.
The attract screens have the blocks, each with the score its player had as
the last game ended. Changing the number of players puts them back where
they start.

## Frames

The Frames window has the program's sprite frames and its animation lists
(Windows menu).

**Frames.** Every frame by its number (0-8ff, and 1000-13ff, the second
table), found by typing its number or picked in the list; *Colour* is the
one it's shown in (an object adds its own to each piece's). A frame is a
list of pieces, each a block of 1 to 8 by 1 to 8 tiles (numbered down
each column) at an offset from the object's place. The picture shows them
over a cross at that place; drag a piece to move it, or type its X and Y,
W and H, first tile, colour, flips and *Behind* (under the foreground
layer) in the table. *Add piece* (a copy of the picked), *Delete piece*,
*Up* and *Down* (the order they're drawn in), *Clear* (nothing drawn),
*Copy in* (another frame's pieces), and *Open tiles* (the picked piece's
tiles in the Editor). An edit that fits in the frame's own record is
written there; a bigger one, or one of a record other frames share, goes
into the free space at the end of the program ROM and the frame's table
entry points there (the old copy is freed if it was there too). The game
runs again with it.

**Animations.** The lists the program steps an object's frame through,
each with its frames played in a loop at *Frames a step* (in the game the
object's code sets how long). *with frame* shows only the lists that have
that frame. Click a frame of the picked list to edit it in the Frames
tab. Type its frames (hex) and press Enter: as many as it has or fewer,
as the lists sit one after another; one that something else points into
can't get shorter past that place. *After its last* says what it does at
its end: stays on its last frame, or goes back to one of its frames (or
to the place outside it that it went back to).

## Layers

Each board draws its picture from a few layers, back to front:

| Board | Layers |
|-------|--------|
| Cabal | Background, Sprites, Text |
| Toki, Blood Bros. | Background, Foreground, Sprites, Text |
| Exzisus | each video chip's tilemap and sprites |

Hiding a layer changes only the picture: the game runs exactly the same.
Where a hidden back layer leaves nothing, the picture is black.

## Colours

Most of these boards keep the palette in RAM, where the game program writes
it. The editor shows tiles in the colours the game uses *now*. Go to the
place in the game where a sprite appears, or pick a colour in the Palette
window, before you judge its colours. *Grey* shows the pens as a grey ramp.
Pen 15 is transparent on most banks (pen 3 for Cabal's 2-bit text); the
editor shows it as the dark backdrop.

The Palette window's *Save* writes the palette as it is now: a `.png` of 16
squares a row (one a pen), or a `.gpl` (a GIMP palette, which GIMP, Aseprite
and Krita read). *Load* reads one back and writes the colours that differ
from the palette now where the ROMs keep them, as one undo step; the game
runs again from its start to show them. Load it at the frame you saved it
at: the palette changes with the scene, and every pen that differs is
written.

- **Exzisus** keeps its palette in PROMs: each pen's 4 bits of red, green
  and blue, rounded to the nearest level its resistors give.
- **Cabal, Toki and Blood Bros.** keep it in RAM, which the program fills
  from tables in the program ROM. The editor finds a row of 16 pens as the
  table that holds it now (every copy of that table changes, as the game
  shows the same colours wherever it uses it), or a pen as the instruction
  that sets it. A pen found neither way is left as it is, and the message
  lists it: in a fade, the colours aren't the table's, so load at a frame
  where the scene shows fully.

## PNG in and out

Draw in any program: graphics go out as PNG and come back in.

- **A block** (the Editor's *PNG out* and *PNG in*): the open tiles as one
  picture, in the colour you see.
- **A whole bank, a run of tiles, a font** (the Tiles window's *Sheet PNG
  out* and *in*): the tiles from *From* (*Count* of them, 0: to the end) as
  one sheet, in cells of *W* x *H* tiles (down columns with *Down
  columns*), *Per row* cells a row, in the Colour. *Font* sets them for one
  of the text bank's fonts, a letter a cell. Read it back with the same
  settings.
- **A character**: the sprites it's made of, put together as the game draws
  them. In the Sprites window (or the Game, with Ctrl), Ctrl+click its
  sprites into the group, or click one and *Add touching*; *PNG out* and
  *in* take the group. On Blood Bros., the Enemy window does the same for
  the frame of its animation it shows.

A picture goes out with the transparent pen as alpha 0, and has to come back
the same size. Each pixel goes to the nearest pen of its colour, and one
with alpha below 128 to the transparent pen; a pen already of that exact
colour stays, so two pens of one colour keep apart. Keep to the colours the
picture went out with, or they're rounded. Only tiles that change are
written, as one undo step, and the message says how many pixels and tiles
changed.

A character's pixel goes to the sprite that shows it: the one on top, or
where that one is transparent the one under it (a flipped sprite's tile
takes it flipped back). A tile it shows twice takes the copy you changed
(two different changes: the first, and the message counts the clash). A
tile is shared by every frame and sprite that uses it, so an edit shows in
all of them. Clearing a pixel over another sprite shows that one there.

## Native mode

*File, Native mode* gives a mod more room than the PCB's ROMs have
(Blood Bros. so far):

- **The program from 100000 to 1fffff**: 1 MB more, past the work RAM and
  the chips at 80000-fffff. The free space the editor puts things in (new
  scenes and their tables, frame copies, moved scripts, its routines) goes
  on there once the ROM's own runs out. The 68000 reads and runs it as ROM.
- **Sprite tiles 2000 to 3fff**: 8192 more, empty at first (pen 15, not
  drawn). Draw them in the Editor (the Sprites bank goes on to 3fff) and
  give them to frame pieces in the Frames window (*first tile* up to 3fff).
  On the PCB a sprite's tile word keeps its low 13 bits (2000 is tile 0
  again); in native mode a word below 4000 is the tile itself, and a
  higher one still its low 13 bits (four of the game's pieces carry such
  bits), so the game plays as it did.

Such a mod plays only in these programs (the games' programs, tadedit and
the libretro core), never on a PCB or in another emulator. It saves as a
patch (`./bloodbro --roms bloodbro.zip --patch mod.tadpatch`), which records
the size each region grew to (version 3 of the format; one with no region
grown is still written as version 2), or with *Save as ROM* as a zip that
plays on its own (`./bloodbro --roms bloodbro-MyMod-1.0.zip`): the PCB's
ROM files with the edits, and for each region grown a file of what's past
the PCB's size (`maincpu.native`, `sprites.native`), which the programs
load after the region's ROMs. Opened in tadedit, such a zip is in native
mode already (and can't leave it). *Export ROM files* is off while it's on
(no EPROMs hold it), and the menu bar shows *(native)*. Turning it on or off is an
edit and undoes like one; it goes off only while the room past the PCB's
is empty (0xff) again.

### Four or six players

*File, Players* (in native mode) makes Blood Bros. a game for 2 (its
own), 4 or 6: players 1, 3 and 5 on player 1's side (cowboys), 2, 4 and
6 on player 2's (Indians), each joining with its own Start while there's
a credit (one count of credits for all, coins from any slot). Players 3
to 6 can start at the title too, as player 1 can: each Start a credit,
one player in; a game begun by player 3 alone has players 1 and 2 out,
free to join later (player 2's Start at the title still brings in
players 1 and 2 for two credits, as on the PCB). The HUD is
all on top: a block of 1UP's size for each, with six 1P, 2P and 3P on
the top line and 4P, 5P and 6P on the one under it, with four 1P and 2P
where 1UP and 2UP were and 3P and 4P under them (no hi score). Each
player has colours of its own, on its clothes, its crosshair and its
number on the HUD: 1 blue and 2 red (the game's), 3 green, 4 yellow, 5
magenta, 6 cyan, and the **Players** window changes them, and each
one's character (see Players above). A player in a continue shows
CONT and its count, one who isn't in START (or COIN) and the credits, by
turns. As a scene ends every player in cheers where it stands, then all
walk off side by side, 5 3 1 2 4 6 from left to right, and the scene goes
on once the last is out. Every player's game is the same: the red bird
comes for each one in, each one's dynamite counts for the script's
dynamite test (shared out per two players), and a player whose game
ends with a high score enters its name: players 1 and 2 on the bottom
line as the game has it, players 3 to 6 in their own HUD blocks (the
name and the clock in the block, ENTER YOUR NAME blinking under it), all
at once, into the one high score table. At the ending every player in
enters its name, and the pictures show both brothers unless only
cowboys or only Indians are left. Players 3 to 6
have their lives after this one and their dynamite
on the next line, each after its number (a ball and a stick, as on the
corners' icons, which players 1 and 2 keep). With only players 1 and 2
in, the game plays as it did. The Flow window and the Debug window's tools
stay: a tool ticked goes over the players' code, in either order, to the
same program. It's an edit, and undoes like one; the board
side and where the code goes are in `docs/hardware/bloodbro.md`.
The Timeline has lanes for all six (`coin3`, `start3`, `p3_up` ... `p6_b3`),
saved in the `.tadtimeline` like players 1 and 2's; pads 3 to 6 play them
live and record them (the keyboard has players 1 and 2).

## Saving

- **Save patch** (Ctrl+S) writes `<set>.tadpatch` beside your ROMs (or in
  `--saves`), or back to the patch you opened; the set opens with it the
  next time. It asks before it writes over a patch that isn't the one
  opened or last saved here (*Write over it*, *Save as...*, *Cancel*). With
  several `--patch` files opened, their edits are all in the game, and it
  writes `<set>.tadpatch` with all of them: none of the files opened is
  written over. A patch records each changed
  ROM region's size and CRC32 as dumped, and the changed bytes. It applies
  only to the same ROMs: a patch made on `toki` applies to its clones that
  share the graphics ROMs, and never to a different dump. Its format is
  described in `src/romset/patch.h`.
- **Mod name and version** names your mod. The patch keeps the name and
  version (and gives them back when it's opened again), and the files you
  save end with them: *Save patch as* suggests `<set>-<name>-<version>.tadpatch`.
  Letters a file name can't hold everywhere are made plain (`ı` → `i`, `ş` → `s`)
  or `_`.
- **Save as ROM** asks for the mod's name and version, then writes every
  file of the set, with the edits, into `<set>-<name>-<version>.zip`: a zip
  that plays on its own (`./bloodbro --roms bloodbro-MyMod-1.0.zip`), its
  parent's files included for a clone. The programs take it for the set it's
  named after; under another name, for the set whose file names it holds.
  It won't write over the ROMs the game was loaded from.
- **Export ROM files** writes every file of the set, with the edits, into a
  folder: the same names, sizes and layout as the dumps (Exzisus' inverted
  tile ROMs are written inverted again). Their CRC32s no longer match the
  original dumps, so the programs warn when they load them (the zip's too).
  That is expected.

## What it can't do yet

Stage and enemy editing come in two modes: **PCB-compatible**, where every
edit fits in the original ROMs and the exported files can be burnt to
EPROMs for the board, and **native** (*Native mode*, above), where the
program and the sprite tiles grow past the ROMs' sizes and only these
programs can run the mod. Native mode is Blood Bros.' only so far.

- **Stages (maps).** Blood Bros.' scene maps can be painted (above). On
  Cabal and Toki, a cell whose word the game read from the ROM can be
  painted there (*Where a cell came from*, above); a cell it worked out
  (from blocks, a decompressor) can't yet: that needs each game's level
  format, which the traces point to. Exzisus (Z80s) isn't traced yet.
- **Enemies and objects.** Blood Bros.' can be edited (above), steps added
  from the Step library into the free space (native mode's too). An enemy's moves are a script each kind of enemy reads in
  its own way: the Enemy window shows the numbers it reads from them, not
  yet the script itself. The other games' enemy tables are still to be
  found.
- **Palettes** load into the ROMs (see Colours) where a colour is in a
  table or an instruction as the game has it; one the program works out
  (a fade, say) can't be traced back yet.
