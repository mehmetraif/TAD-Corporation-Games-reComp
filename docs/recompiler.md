# The 68000 recompiler

`tadrecomp-gen` turns the 68000 program in **your own dump** of Cabal, Toki
or Blood Bros. into C++. Build that C++ into the programs, and they run it
in place of the interpreter. The results are the same as interpreting, cycle
for cycle: the same frames, the same sound, the same bus accesses at the same
times.

The generated C++ is the game's program in another form. It is made on your
machine from your dump, built there and used there. **Never share it, commit
it or ship it.** The repository's `.gitignore` leaves out files named the way
`tadrecomp-gen` names them.

## Using it

1. **Play with `--cover`.** The generator finds code by following it from the
   exception vectors. Games also jump through tables of addresses, and it
   can't follow those, so let the program record what ran:

   ```sh
   ./bloodbro --roms ~/roms/bloodbro.zip --cover ~/tadgen/bloodbro.cover
   ```

   Every run adds to the file. Watch the attract mode, play through as many
   stages as you can, and try the test mode. With `--cover`, the program
   interprets everything.

   On Blood Bros., the headless runner's agent plays the game through to its
   ending for you. Every enemy dies of one hit, bosses too; nothing hits
   player 1 (it blinks, as when it comes back), and it keeps its lives:

   ```sh
   ./tadrecomp-headless --roms ~/roms/bloodbro.zip --agent --frames 200000 --cover ~/tadgen/bloodbro.cover
   ./tadrecomp-headless --roms ~/roms/bloodbro.zip --agent --scene 5-4 --frames 30000 --cover ~/tadgen/bloodbro.cover
   ```

   It prints the frame the ending came at. `--scene` begins games at a
   scene. The ending runs the staff roll, then the name entry and the high
   scores. For the DIP switch screen, hold a button as the board starts,
   for example `--press 0:p1_b1`. Its start button leaves the screen.

2. **Generate:**

   ```sh
   ./tadrecomp-gen --roms ~/roms/bloodbro.zip --cover ~/tadgen/bloodbro.cover --out ~/tadgen/bloodbro
   ```

   It prints how many instructions it found and how many became C++:

   ```
   bloodbroja: 11782 instructions found, 11736 as C++, 46 interpreted; 12 functions in 3 files in ~/tadgen/bloodbro
   ```

3. **Build** with the folder (or several, separated by `;`):

   ```sh
   cmake -S . -B build -DTADRECOMP_RECOMP_DIR=$HOME/tadgen/bloodbro
   cmake --build build
   ```

4. **Run.** The program prints `68000: native code generated from bloodbroja
   (11782 instructions)` when it finds code for your dump. It chooses the code
   by the program ROM's size and CRC-32. If the ROM differs, as after a
   `--patch` that changes the program, it interprets instead. `--interpret`
   turns the generated code off, to compare.

Code the generator didn't find still runs: the interpreter runs it. More
coverage only means more of the program runs as C++. To add more, play again
with `--cover` and generate again.

## How it works

- **Finding code**: recursive descent from vectors 1-63 and from the
  `--cover`/`--entry` addresses. It follows branches, `jsr`, `jmp` and `bsr`
  to known addresses, and `dbcc`. Every instruction decodes to the same
  handler the interpreter would run (`m68k::classify`).
- **Functions**: up to 1024 instructions each (`--chunk`). Each is a `switch`
  on PC to the instruction's label. Branches inside a function are `goto`s.
  Anything else (`rts`, jumps through registers, other functions) returns to
  the dispatcher.
- **Each instruction** does what the interpreter's handler does. It reads and
  writes the bus in the same order with the same sizes. It sets the flags
  with the same code (`src/cpu/m68k/m68k_alu.h`). Then it adds the same
  cycles.
- **Interrupts** are taken where the interpreter takes them, between
  instructions:
  - After a bus access, the code returns to `Cpu::run()` if the IPL pins
    changed or an interrupt is due.
  - It also returns when the cycles the board asked for are spent.
  - Bus handlers see the cycle count of the instruction's start, as with the
    interpreter. Wait states they add (`Cpu::add_cycles`) count too.
- **Left to the interpreter**:
  - instructions that read or set SR or take exceptions: `move to/from SR`,
    `move to CCR`, `andi/ori/eori to CCR/SR`, `move usp`, `rte`, `rtr`,
    `stop`, `trap`, `trapv`, `chk`;
  - BCD (`abcd`, `sbcd`, `nbcd`), `movep`, `tas`, `reset`, the
    `-(Ay),-(Ax)` forms of `addx`/`subx`, line A/F and illegal opcodes;
  - any instruction whose operand address turns out odd at run time (the
    address error);
  - a `move` whose source `(An)+`/`-(An)` feeds its destination's address.

  The generated code calls the interpreter for one instruction and goes on.
  Divide by zero and `rts` to an odd address go through the same exception
  code as the interpreter's.

## Checks

- `m68k_lockstep` (built and run by `ctest`):
  - `m68k_fuzz_rom` writes a ROM of short loops of random instructions, with
    every vector pointing into them, and the build generates C++ from it.
  - The test runs that code next to the interpreter in 4,000 rounds of random
    slices of `run()`. It starts each round from random registers. It changes
    the IPL pins between slices, and inside them through a latch on the bus,
    with wait states from a bus handler.
  - After each slice, registers, cycles, address errors and every bus access
    (address, value, cycle) must agree.
  - `m68k_lockstep ROM --seed N --rounds N` runs more.
- `<board>_native` (cabal, toki, bloodbro): code generated from each board's
  synthetic set. It must give the same last frame and sound as `--interpret`
  and `--cover`.
- On your dump: run the headless program with and without `--interpret` and
  compare. With a Blood Bros. (Japan, bloodbroja) dump, we ran:
  - attract mode for 30,000 frames;
  - three 25,000-frame games with scripted inputs.

  The last frame and the WAV were the same, byte for byte, either way. Over
  a 1,200-frame run (coin, start, firing), the program as a whole was about
  1.5 times faster. Most of what is left is the Z80, the sound chips and the
  video.
