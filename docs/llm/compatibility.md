# Compatibility

Which games and test ROMs run, and what was learned getting them there. The supported mappers are
listed in the README, and how the games are tested is in [testing.md](testing.md).


## Header database

A ROM file's header says which cart it is, and is often wrong. `assets/nes20.db` (the DB, in the
notes below) holds the right header for each ROM it lists, and replaces the file's.

* **Where it's read.** The PC reads a copy in the current folder, and refuses to start without a
  valid one ([pc.md](pc.md#running)). The board reads it in place in flash, where `device.py` writes
  it when it changed ([firmware.md](firmware.md#flash)). `mite_headless --no-nes20-db` goes without
  it, as the test ROM scripts do.
* **How it's made.** `scripts/make_nes20_db.py` makes it from the NES 2.0 XML database
  (`nes20db.xml`). The test ROMs in the database are left out: it lists blargg's without the PRG RAM
  where they report their results.
* **Matching.** A file is matched by the CRC-32 of what follows its header, and also by that of the
  part that its header's sizes cover, to drop bytes appended to the file. Saves are keyed by the ROM
  as loaded, so such dumps share them.
* **Format.** It keeps header bytes 4-15 of every ROM, including those the emulator doesn't use yet,
  such as the expansion device. To stay small, it holds the sizes, the PCB and the rest in three
  tables, because each part repeats far more often than whole headers do: half of the distinct
  headers belong to a single ROM. The smallest split would mix unrelated bytes, to save 2 KiB more.
  Coding the records with fewer bits (Rice codes, Huffman) would save another 20% at most, at the
  cost of a decoder here and in `device.py`.
* **A new database** also applies to the ROMs already in the board's flash. The ROM cache finds an
  entry by its header too, so the next start of a ROM whose header changed misses the old entry, and
  copies the ROM again or refuses it. The old entry can't be patched, and stays until the cache
  needs its space.


## Regions

A game's region is byte 12 of a NES 2.0 header, from the database or the file.

* **PAL games are refused**, as their timing differs from the emulator's.
* **Multi-region games** run as NTSC.
* **Dendy games** get the longer frames they were made for
  ([architecture.md](architecture.md#dendy-games)), but at 60 Hz. The main gaps for Dendy ROMs are
  mappers 58, 163, 224 and 256.


## Games

The games tested during development, by iNES mapper. The notes give a game's PCB variant or
submapper, its quirks, and how far it was played.

### Mapper 0 (NROM)

| ROM | Notes |
| --- | --- |
| Balloon Fight | |
| Galaxian | |
| Mario Bros. | |
| Ms. Pac-Man (Namco) | |
| Slalom | |
| Super Mario Bros. | |

### Mapper 1 (MMC1)

| ROM | Notes |
| --- | --- |
| A Ressha de Ikou | SZROM |
| Bases Loaded II: Second Season | |
| Bill & Ted's Excellent Video Game Adventure | Requires dummy writes |
| Blaster Master | |
| BreakThru | Runs the unofficial opcode $9E soon after Start |
| Castlevania II: Simon's Quest | |
| Day Dreamin' Davey | |
| Dr. Mario | Submapper 5 |
| Dragon Warrior III | SUROM |
| Final Fantasy | |
| Final Fantasy I, II | SXROM |
| Indiana Jones and the Last Crusade (Taito) | |
| The Legend of Zelda | |
| The Money Game | MMC1A |
| Ninja Gaiden | |
| Rad Racer | |
| Romance of the Three Kingdoms | SOROM |
| Sesame Street: ABC & 123 | Start in Astro Grover hangs unless a reset write updates the banks at once |
| Zelda II: The Adventure of Link | |

### Mapper 2 (UxROM)

| ROM | Notes |
| --- | --- |
| Alwa's Awakening: The 8-Bit Edition | 512 KiB, beyond the 4 bank bits of the PCB |
| Contra | Submapper 2 |

### Mapper 3 (CNROM)

| ROM | Notes |
| --- | --- |
| Adventure Island | Submapper 2 |
| Arkista's Ring | Submapper 2 |
| Cybernoid: The Fighting Machine | Submapper 2; [bus conflicts](https://nerdlypleasures.blogspot.com/2018/09/exciting-developments-for-nes-roms.html) |
| Family Trainer 4: Jogging Race | 128 KiB of CHR ROM, beyond the PCB's 2 bank bits. Not played: the game needs a mat |
| The Last Starfighter | Controller open bus (see [architecture.md](architecture.md#open-bus)) |
| Paperboy | Controller open bus |

### Mapper 4 (MMC3)

| ROM | Notes |
| --- | --- |
| Adventures of Lolo 2 | |
| Aladdin (Super Game) | Submapper 4 (older MMC3 IRQs), which its iNES header doesn't give: needs a NES 2.0 header, which `nes20.db` gives |
| Alien 3 | Submapper 3 |
| Burai Fighter | |
| Captain Planet and the Planeteers | Controller open bus |
| Crystalis | |
| Dirty Harry | Controller open bus |
| Dragon Quest (pirate) | Dendy. Crashes at boot without the Dendy lines |
| Felix the Cat | |
| Full Quiet | |
| G.I. Joe: A Real American Hero | |
| G.I. Joe: The Atlantis Factor | |
| The Incredible Crash Dummies | |
| Indiana Jones and the Temple of Doom | |
| Infiltrator | Controller open bus |
| Jurassic Park | |
| Little Samson | |
| Low G Man: The Low Gravity Man | |
| Mad Max | Controller open bus |
| Mickey's Safari in Letterland | Submapper 3; [forum thread](https://forums.nesdev.org/viewtopic.php?t=15678) |
| Minelvaton Saga (mapper hack) | Runs from its trainer, in battery RAM |
| Mother | Reloads IRQs from the latch; switches CHR banks mid-scanline |
| Ninja Gaiden II: The Dark Sword of Chaos | |
| Rad Racer II | |
| Shadow of the Ninja | |
| Star Trek: 25th Anniversary | |
| StarTropics | Submapper 1 |
| Super Mario Bros. 2 | |
| Super Mario Bros. 3 | |
| Teenage Mutant Ninja Turtles II: The Arcade Game | |
| Wario's Woods | |
| Xing Ji Wu Shi: Super Fighter | Dendy. Fails in about 1 of 4 runs of 2 minutes with the Dendy lines (a crash, or back to the title screen), as with 312 lines and the devices running, but not without them |

### Mapper 5 (MMC5)

Not emulated: PCM audio and the MMC5A's registers. Code can't run from ExRAM.

| ROM | Notes |
| --- | --- |
| Castlevania III: Dracula's Curse | |
| Gemfire | Extended attributes |
| Just Breed | Extended attributes |
| Laser Invasion | |
| Metal Slader Glory | |
| Romance of the Three Kingdoms II | Extended attributes |
| Uchuu Keibitai SDF | Vertical split: the ship stats on the right in the intro, from about frame 560 with no input |
| Uncharted Waters | Extended attributes |

### Mapper 7 (AxROM)

| ROM | Notes |
| --- | --- |
| Battletoads | Submapper 2 |
| Cobra Triangle | Requires dummy reads; slow (OAM DMA, PPU data writes, PPU status polling) |
| IronSword: Wizards & Warriors II | Requires dummy reads |
| Marble Madness | Submapper 1 |
| Time Lord | Submapper 2 |
| Wizards & Warriors III: Kuros...Visions of Power | Submapper 2 |

### Mapper 9 (MMC2)

| ROM | Notes |
| --- | --- |
| Mike Tyson's Punch-Out!! | Latches on sprites (title cards) and the unseen 33rd and 34th tile reads (status bar) |

### Mapper 10 (MMC4)

The latches see the pattern reads of the background (on cache misses, which suffice), sprites and
`$2007`, but not those of the pre-render scanline, nor the background reads while only sprites are
shown. On hidden frames, the background is still drawn and the sprites loaded.

| ROM | Notes |
| --- | --- |
| Famicom Wars | |
| Fire Emblem: Ankoku Ryuu to Hikari no Tsurugi | |
| Fire Emblem Gaiden | |

### Mapper 11 (Color Dreams)

| ROM | Notes |
| --- | --- |
| Baby Boomer | |
| Castle of Deceit | |
| Crystal Mines | |

### Mapper 13 (CPROM)

| ROM | Notes |
| --- | --- |
| Videomation | 16 KiB CHR RAM, which the header may not give |

### Mapper 15 (K-1029 / K-1030P)

The multicarts' PCB write-protects CHR RAM in its NROM modes (Urban Champion writes to it). The
mapper hacks need writable CHR RAM, which carts with PRG RAM get.

| ROM | Notes |
| --- | --- |
| 100-in-1 Contra Function 16 (pirate copy) | |
| 168-in-1 New Contra Function 16 | |
| ShangHai Tycoon | Dendy. Crashed in 1 of 12 runs without the Dendy lines |
| Yuefei | Waixing mapper hack, as most others |
| Doraemon (mapper hack) | Runs from its trainer |
| Crazy Climber (mapper hack) | Black screen with `nes20.db`: without PRG RAM, it gets the PCB's write-protected CHR RAM |

### Mappers 16, 153, 157 and 159 (Bandai FCG / LZ93D50)

Submapper 4 of mapper 16 is the FCG-1 / FCG-2, submapper 5 and mapper 159 the LZ93D50. All but
Crayon Shin-chan set the IRQ every frame, and none was compared with a running emulator.

The carts with a battery save to a serial EEPROM: 256 bytes on mapper 16, 128 on mapper 159. The
save file holds just those bytes, in the bit order other emulators use. Only SD Gundam Gaiden 3 and
Magical Taruruuto-kun were saved and restarted. The others ran with an empty EEPROM.

Famicom Jump II has 8 KiB of PRG RAM instead, which starts as $FF on a new save: the game crashes
when it holds zeroes, as NESdev says.

Mapper 157 is the Datach barcode reader, which isn't emulated, so nothing can ever be scanned.
Dragon Ball Z, SD Gundam and Yu Yu Hakusho ask for a scanned character card and stop there. Its
256-byte EEPROM saves as on mapper 16 (tested with J.League, on the PC), in one file per game,
whereas the real unit shares one EEPROM between its games. Battle Rush also has a 128-byte X24C01 in
the cart, where it keeps the robots built in the factory: its save file holds the 256 bytes, then
those 128. Without that chip, the game waits about 20 seconds at startup for answers that never
come.

Sakigake, Dragon Ball 3, Crayon Shin-chan, SD Gundam Gaiden 3, Dragon Ball Z III, Magical
Taruruuto-kun and Famicom Jump II matched `mite_headless` on the RP2040 and both RP2350 cores
(`--verify`, 2,400 frames), without the SD card.

| ROM | Mapper | Notes |
| --- | --- | --- |
| Akuma-kun: Makai no Wana | 16 | Story screens only |
| Battle Rush: Build Up Robot Tournament (Datach) | 157 | Builds a robot and saves it, on the PC |
| Crayon Shin-chan: Ora to Poi Poi (Datach) | 157 | Plays without a card |
| Dragon Ball Z: Gekitou Tenkaichi Budoukai (Datach) | 157 | Stops at the card prompt |
| Crayon Shin-chan: Ora to Poi Poi | 16 | |
| Dragon Ball: Daimaou Fukkatsu | 16 | |
| Dragon Ball 3: Gokuu Den | 16 | |
| Dragon Ball Z Gaiden: Saiya Jin Zetsumetsu Keikaku | 16 | Story screens only |
| Dragon Ball Z II: Gekishin Freeza!! | 16 | |
| Dragon Ball Z III: Ressen Jinzou Ningen | 16 | Story screens only |
| Dragon Ball Z: Kyoushuu! Saiya Jin | 159 | |
| Famicom Jump: Eiyuu Retsuden | 16 | Story screens only |
| Famicom Jump II: Saikyou no 7 Nin | 153 | Opening only, battery |
| J.League Super Top Players (Datach) | 157 | Plays a match without a card, saves |
| Magical Taruruuto-kun: Fantastic World!! | 159 | Saves |
| Magical Taruruuto-kun 2: Mahou Daibouken | 159 | Menus only |
| Meimon! Daisan Yakyuubu | 16 | |
| Nishimura Kyoutarou Mystery: Blue Train Satsujin Jiken | 16 | Story screens only |
| Rokudenashi Blues | 16 | Story screens only |
| Sakigake!! Otoko Juku: Shippuu Ichi Gou Sei | 16 | |
| SD Gundam: Gundam Wars (Datach) | 157 | Stops at the card prompt |
| SD Gundam Gaiden: Knight Gundam Monogatari | 159 | |
| SD Gundam Gaiden: Knight Gundam Monogatari 2: Hikari no Knight | 16 | |
| SD Gundam Gaiden: Knight Gundam Monogatari 3: Densetsu no Kishi Dan | 16 | Saves |
| Ultraman Club: Supokon Fight! (Datach) | 157 | Stops at the player entry |
| Yu Yu Hakusho: Bakutou Ankoku Bujutsukai (Datach) | 157 | Stops at the card prompt |

### Mapper 18 (Jaleco SS88006)

No voice samples. PRG RAM's protection isn't implemented.

| ROM | Notes |
| --- | --- |
| Goal!! | Menus only |
| Jajamaru Gekimaden: Maboroshi no Kinmajou | Menus only, battery |
| The Lord of King |  |
| Magic John |  |
| Mezase! Top Pro: Green ni Kakeru Yume | Menus only, battery |
| Moe Pro! '90: Kandou Hen | Menus only |
| Moe Pro!: Saikyou Hen | Menus only |
| Ninja Jajamaru: Ginga Daisakusen |  |
| Pizza Pop! |  |
| Plasma Ball | Menus only |
| Saiyuuki World 2: Tenjoukai no Majin |  |
| Shin Moero!! Pro Yakyuu |  |
| Terao no Dosukoi Oozumou | Menus only |
| Toukon Club |  |
| Tsuru Pika Hagemaru: Mezase! Tsuru Seko no Akashi | Menus only |
| USA Ice Hockey in FC | Menus only |

### Mapper 19 (Namco 129 / 163)

On carts without sound (submappers 1 and 2), the chip's 128 bytes of internal RAM follow the PRG RAM
in the save file, as in Mesen's files. Some of these carts save only there. On carts with sound,
that RAM holds the channels' positions, which change all the time, and the carts save in PRG RAM.
Their save file holds only the PRG RAM, so Mesen's files for them have a different size and are
refused.

Nametables from CHR ROM are copied to two read-only pages, so at most two different ROM pages show
at once (Mindseeker's title uses two, Mappy Kids one). Pattern tables from nametable RAM aren't
supported: no game logged over 6,000 frames selected them.

The sound level is the same for all carts: the full range of a single channel is about 15.5 dB above
an APU square, whereas carts measure 11 to 19.5 dB. It wasn't compared by ear with another emulator
or a real cart.

| ROM | Notes |
| --- | --- |
| Battle Fleet | Saves in the chip's RAM |
| Digital Devil Story: Megami Tensei II | Menus only, saves |
| Dokuganryuu Masamune | Saves in the chip's RAM |
| Dragon Ninja |  |
| Erika to Satoru no Yume Bouken |  |
| Famista '90 | Menus only, saves in the chip's RAM |
| Final Lap | Two players' split screen stable (IRQ) |
| Hydlide 3: Yami kara no Houmonsha | Menus only, saves in the chip's RAM |
| Juvei Quest | Menus only, saves |
| Kaijuu Monogatari | Menus only, saves in the chip's RAM |
| King of Kings | Saves |
| Mappy Kids | ROM nametables |
| Mindseeker | Menus only, ROM nametables, saves in the chip's RAM |
| Namco Classic | Menus only |
| Namco Classic II | Menus and a hole's first screen |
| Rolling Thunder (Japan) |  |
| Sangokushi: Chuugen no Hasha | Menus only, saves |
| Sangokushi II: Haou no Tairiku | Saves |
| Star Wars (Namco) |  |
| Youkai Douchuuki |  |

### Mapper 20 (Famicom Disk System)

`.fds` files, with or without their header, need the BIOS: Rev 1 or the Twin Famicom's (see
[architecture.md](architecture.md#famicom-disk-system)). When a game asks for another side, the
quick menu's `Flip to side B` inserts it, unless the game asks the BIOS for it directly.

Some games come on two disks, dumped as a file each, and a running game can't reach another file.
`scripts/fds_join.py` joins a game's files into one, in disk order, and the quick menu then steps
through all its sides (`Insert disk 2A` after side 1B). The known cases:

* One game on two disks, whose second doesn't boot alone: Tantei Jinguuji Saburou - Kiken na Futari,
  Famicom Tantei Club and its Part II, and the unlicensed Bodyconquest I, Kind Gal's, Tenshitachi no
  Houkago and Fruits Mahjong 1 to 4. On a console too, booting the second disk stops in the BIOS:
  the Tantei Club's Kouhen (second part) has no license screen (`ERR.20 DISK TROUBLE`), and its 3DS
  release is numbered as a second disk (`ERR.08`).
* A Kouhen sold separately, which boots and then asks to load from the disk of the Zenpen (first
  part): Shin Onigashima, Yuuyuuki and Time Twist. Once joined, insert the Kouhen's disk and reset.

| ROM | Notes |
| --- | --- |
| Backgammon | Title |
| Famimaga Disk Vol. 1: Hong Kong | Title |
| Golf | Attract mode |
| Goonies | Loads again after Start |
| Graphic Editor Hokusai - Ver 1.2 | |
| Ice Climber | Title |
| Jingorou | Menu |
| Knight Move | Attract mode |
| Othello | Title. Its header counts 2 sides, for 1 |
| Pro Wres | Attract mode |
| Smash Ping Pong | Attract mode |
| Soccer | Title |
| Solomon no Kagi | Title |
| Super Mario Bros. 2 (Japan) | |
| Vs. Excitebike (Virtual Console) | Asks the BIOS for side B after Start, which goes in by itself |
| Zelda no Densetsu: The Hyrule Fantasy | Asks for side B at the title |
| Yume Koujou Doki Doki Panic | Asks for side B |

### Mappers 21, 22, 23 and 25 (Konami VRC2 / VRC4)

Each mapper number covers two ways of wiring the registers. Without a submapper (old headers), both
wirings are decoded at once, and the chip is treated as a VRC4: VRC2 games don't write its extra
registers. VRC2's latch at `$6000` (which some games read back) is emulated as PRG RAM, added when
the header has none. Not emulated: VRC4's PRG RAM disable bit and external select (`$9003`).

| ROM | Notes |
| --- | --- |
| Akumajou Special: Boku Dracula-kun | 23 |
| Bio Miracle Bokutte Upa | 25 |
| Contra (Japan) | 23, VRC2 latch at `$6000` |
| Crisis Force | 23, submapper 2 |
| Dragon Scroll: Yomigaerishi Maryuu | 23 |
| Ganbare Goemon 2 | 23, VRC2 latch at `$6000` |
| Ganbare Goemon Gaiden: Kieta Ougon Kiseru | 25 (VRC2) |
| Ganbare Goemon Gaiden 2: Tenka no Zaihou | 21 |
| Ganbare Pennant Race! | 22 |
| Getsufuu Maden | 23 |
| Gradius II | 25 |
| Jarinko Chie: Bakudan Musume no Shiawase Sagashi | 23 |
| Parodius Da! | 23 |
| Racer Mini Yonku: Japan Cup | 25 |
| TwinBee 3: Poko Poko Daimaou | 22 |
| Wai Wai World | 23 |
| Wai Wai World 2: SOS!! Paseri Jou | 21 |

### Mappers 24 and 26 (Konami VRC6)

Only CHR banking mode 0, and no nametables from CHR ROM. NESdev says the commercial games keep
`$B003`'s bit 5 set, but Esper Dream 2 clears it at boot, while it writes to the nametables.

| ROM | Notes |
| --- | --- |
| Akumajou Densetsu | 24, no PRG RAM |
| Esper Dream 2: Aratanaru Tatakai | 26, battery RAM |
| Mouryou Senki Madara | 26, battery RAM |

### Mapper 28 (Action 53)

Tested with 22 games started from the menus of the ROMs below, which use the PRG modes 0, 2 and 3.
None of those used a one-screen mode.

| ROM | Notes |
| --- | --- |
| Action 53 Vol. 3: Revenge of the Twins | |
| Action 53 Vol. 4: Actually 54 | The whole 2 MiB ROM: menu and one game, on the PC |
| Action 53 Vol. 4: Actually 54 (part 1 of 4) | |
| Action 53 Vol. 4: Actually 54 (part 2 of 4) | |
| Double Action Blaster Guys (Action 53 bundle) | Menu and game |
| Streemerz (Action 53 bundle) | Menu and game |

### Mapper 30 (UNROM 512)

Games with a battery save by rewriting one 8 KiB piece of the flash, kept in `battery.sav` (see
[architecture.md](architecture.md#battery-ram)). Writes to another piece are ignored, as are erasing
the whole flash and asking for its ID, which the Mischief Castle demo has code for but no direct
caller. Bus conflicts aren't emulated: the three games with submapper 2 below wrote no value
differing from the ROM in 3,600 frames. No game with four-screen nametables or submappers 3 or 4 was
available to test.

| ROM | Notes |
| --- | --- |
| Battle Kid: Fortress of Peril | Submapper 2. Reached the first dialogue |
| Dungeons & Doomknights | Submapper 1. Saved and continued, played on the PC |
| KUBO 3 | Submapper 1 |
| Mischief Castle (demo) | Submapper 1. Has save code, whose trigger wasn't found, and a save made by force changed nothing seen |
| Mystic Origins | Submapper 2. ~86 register writes per frame |
| Twin Dragons | Submapper 2. One-screen, switched by bit 7 |

### Mapper 32 (Irem G-101)

| ROM | Notes |
| --- | --- |
| Ai Sensei no Oshiete: Watashi no Hoshi | The only game using the other PRG arrangement |
| Image Fight |  |
| Kaiketsu Yancha Maru 2: Karakuri Land |  |
| Major League | Submapper 1: hard-wired one-screen layout, `$9000` disabled |
| Meikyuu-jima |  |
| Perman |  |
| Perman Part 2 |  |

### Mapper 33 (Taito TC0190)

| ROM | Notes |
| --- | --- |
| Akira | Menus only |
| Bakushou!! Jinsei Gekijou | Menus only |
| Bakushou!! Jinsei Gekijou 2 | Menus only |
| Don Doko Don |  |
| Golfkko Open |  |
| Insector X |  |
| Operation Wolf |  |
| Power Blazer |  |
| Takeshi no Sengoku Fuuunji | Menus only |

### Mapper 34 (BNROM / NINA-001)

| ROM | Notes |
| --- | --- |
| Deadly Towers | Submapper 2 |
| Impossible Mission II | |
| Lizard | 512 KiB, beyond the PCB's 2 bank bits |

### Mapper 35 (J.Y. Company ASIC with PRG RAM)

[Mapper 209](#mapper-209-jy-company-asic-with-rom-nametables) with 8 KiB of PRG RAM, as NESdev says.
Wario Land 2 writes the ASIC IRQ mode (`$C001`) and XOR (`$C006`), and with the ASIC IRQ, its status
bar starts on the same line as in Kirby's Adventure, which it was made from.

It reaches gameplay with its scripted input.

| ROM | Notes |
| --- | --- |
| Wario Land 2 | |

### Mappers 36, 132, 136, 147, 172 and 173 (TXC and Sachen's protection chip)

Reads of the chip's register reach it at $4100, as for mappers 143 and 150. All were tested with
scripted inputs and screenshots.

| ROM | Notes |
| --- | --- |
| Strike Wolf | Mapper 36 |
| Rad Racket: Deluxe Tennis II | Mapper 132 |
| Weilai Xiaozi: Joy Van Kid | Mapper 136 |
| Challenge of the Dragon | Mapper 147 |
| Venice Beach Volleyball | Mapper 172 |
| Xiao Mali | Mapper 173, 8 KiB of CHR that the chip can turn off |
| Zhanguo Sichuan Sheng | Mapper 173 |

### Mapper 41 (Caltron 6-in-1)

NESdev says the CHR bank register has bus conflicts, which aren't emulated: while it's enabled, all
the writes logged in the six games matched the ROM's byte.

| ROM | Notes |
| --- | --- |
| Caltron: 6 in 1 | All six games, and reset returning to the menu |

### Mapper 46 (Rumble Station)

| ROM | Notes |
| --- | --- |
| Rumble Station: 15 in 1 | Five of the games (1, 3, 6, 10, 15), and reset returning to the menu |

### Mapper 47 (NES-QJ)

| ROM | Notes |
| --- | --- |
| Super Spike V'Ball + Nintendo World Cup | Both games |

### Mapper 48 (Taito TC0690)

An MMC3 counter whose IRQ comes later, by 22 CPU cycles, or by 6 on submapper 1. Those are Mesen's
numbers, tuned to the games: the PCB's timing isn't documented.

| ROM | Notes |
| --- | --- |
| Bakushou!! Jinsei Gekijou 3 | Menus only |
| Bubble Bobble 2 |  |
| Captain Saver |  |
| Don Doko Don 2 |  |
| The Flintstones: The Rescue of Dino & Hoppy |  |
| The Jetsons: Cogswell's Caper | Submapper 1 |

### Mappers 64 and 158 (Tengen RAMBO-1)

Leaving the counter's cycle mode runs its last clock at once, not at the next prescaler step, which
Skull & Crossbones doesn't mind.

| ROM | Notes |
| --- | --- |
| Alien Syndrome | Mapper 158 |
| Hard Drivin' (prototype) |  |
| Klax |  |
| Road Runner |  |
| Rolling Thunder |  |
| Shinobi |  |
| Skull & Crossbones | Uses cycle mode, switching modes every frame |
| Xybots (prototype) |  |

### Mapper 65 (Irem H3001)

| ROM | Notes |
| --- | --- |
| Daiku no Gen-san 2: Akage no Dan no Gyakushuu |  |
| Kaiketsu Yancha Maru 3: Taiketsu! Zouringen |  |
| Spartan X 2 |  |

### Mapper 66 (GxROM)

| ROM | Notes |
| --- | --- |
| Super Mario Bros. + Duck Hunt | |

### Mapper 67 (Sunsoft-3)

| ROM | Notes |
| --- | --- |
| Fantasy Zone II: Opa-Opa no Namida |  |
| Mito Koumon: Sekai Manyuu Ki |  |

### Mapper 68 (Sunsoft-4)

After Burner reads its sea from nametables in CHR ROM. It writes the page registers every frame, but
their values changed in only 475 of 4,000 frames, always between frames, each change a 1 KiB copy.

The Nantettatte!! Baseball add-on cassettes must answer for 107,520 CPU cycles: with 107,000 or
108,000, or if they never stop, the game shows that the data set is wrong. The game counts the
cycles its code takes, so this time keeps running through overclocking's extra lines. Reads after
the end get the cart's ROM rather than open bus, which passes.

| ROM | Notes |
| --- | --- |
| After Burner (Japan) | Gameplay |
| After Burner (USA) | Gameplay |
| Maharaja | Saves. Only its first scenes |
| Nantettatte!! Baseball | Saves. Plays an at-bat |
| Nantettatte!! Baseball + Ko-Game Cassette: '91 Kaimaku Hen | Own team list, plays an at-bat |
| Nantettatte!! Baseball + Ko-Game Cassette: OB All Star Hen | Own team list, plays an at-bat |

### Mapper 69 (Sunsoft FME-7, 5A, 5B)

| ROM | Notes |
| --- | --- |
| Barcode World | Battery RAM |
| Batman | |
| Batman: Return of the Joker | |
| Dynamite Batman | |
| Gimmick! | The only game using the 5B's sound |
| Gremlin 2: Shinshu Tanjou | |
| Hebereke | |
| Honoo no Toukyuuji: Dodge Danpei | ROM at `$6000` |
| Honoo no Toukyuuji: Dodge Danpei 2 | Battery RAM |
| Pyokotan no Daimeiro | |

### Mappers 70 and 152 (Bandai 74161 / 7432)

| ROM | Notes |
| --- | --- |
| Family Trainer 5: Meiro Daisakusen | 70. Needs the mat |
| Family Trainer 6: Manhattan Police | 70. Needs the mat |
| Kamen Rider Club | 70 |
| Space Shadow | 70. Stays on its title: needs the light gun |
| Arkanoid II | 152 |
| Gegege no Kitarou 2: Youkai Gundan no Chousen | 152 |
| Pocket Zaurus: Juu Ouken no Nazo | 152 |
| Saint Seiya: Ougon Densetsu | 152 |

### Mapper 71 (Camerica)

| ROM | Notes |
| --- | --- |
| Bee 52 | |
| Fire Hawk | |
| Micro Machines | |
| MiG 29: Soviet Fighter | |

### Mappers 72 and 92 (Jaleco JF-17 / JF-19)

No voice samples, and no bus conflicts (Pinball Quest has some, on bits that don't matter).

| ROM | Notes |
| --- | --- |
| Moero!! Juudou Warriors | 72 |
| Moero!! Pro Tennis | 72 |
| Pinball Quest | 72 |
| Moero!! Pro Soccer | 92 |
| Moero!! Pro Yakyuu '88: Ketteiban | 92 |

### Mapper 73 (Konami VRC3)

| ROM | Notes |
| --- | --- |
| Salamander |  |

### Mappers 74, 191, 192 and 195 (MMC3 with CHR RAM besides the CHR ROM)

Chinese translations that draw their text into CHR RAM, while their graphics stay in CHR ROM. Like
TQROM (119), the PCB sends some of the MMC3's CHR bank numbers to RAM: banks `$08`-`$09` on 74
(Waixing 43-393 and others, 2 KiB), `$08`-`$0B` on 192 (Waixing FS308, 4 KiB), and those with bit 7
set on 191 (2 KiB). The RAM size is the PCB's, whatever the header says: NESdev would take it from a
NES 2.0 header on 74 and 192, and the DB's agree.

On 195 (Waixing FS303), the RAM moves. The PCB's logic sees only the CHR address lines, so a game
picks the RAM's place by writing through the PPU to a bank with bit 7 set, which is always ROM. Bits
1, 3 and 6 of that bank pick one of seven places, or none (NESdev has the table). Both games write
to bank `$82` at boot, which puts the RAM at `$00`-`$03`. At power-on, the RAM is at `$28`-`$2B`
(`$80`).

No tested game needs 191's outer bank (submapper 1, with 256 KiB of CHR ROM), or the 195 variant
with 4 KiB of PRG RAM at `$5000-$5FFF` (God Slayer). Mapper 194, with RAM at banks `$00`-`$01`,
lacks a game to test it too.

All but mapper 192's games reach gameplay with their scripted input. Those three stop at their name
entry, where a pen draws the name on a grid: the D-pad doesn't move it, as on Yinglie Qunxiazhuan's
mapper 176 release.

| ROM | Notes |
| --- | --- |
| Dai-4-ji Jiqiren Daizhan (Robot War IV) | Mapper 74. Saves |
| Jia A: China Soccer League for Division A | Mapper 74. Its menus |
| Jijia Zhanshi | Mapper 74 |
| Du Shen: Zhi Shai Zhanshi | Mapper 191 |
| Sugoro Quest: Dice no Senshitachi | Mapper 191 |
| Jianxia Qingyuan | Mapper 192. Name entry |
| Shaonian Youxia: Guangming Zhi Shen (Young Chivalry) | Mapper 192. Name entry |
| Yinglie Qunxiazhuan | Mapper 192. Name entry |
| Du Shen: Numen Wager | Mapper 195 |
| Du Wang: Moses Wager | Mapper 195 |

### Mapper 75 (Konami VRC1)

| ROM | Notes |
| --- | --- |
| Exciting Boxing | Needs its accessory |
| Ganbare Goemon!: Karakuri Douchuu |  |
| Jajamaru Ninpou Chou |  |
| King Kong 2: Ikari no Megaton Punch |  |
| Moero!! Junior Basket: Two on Two |  |
| Tetsuwan Atom |  |

### Mapper 76 (NAMCOT-3446)

| ROM | Notes |
| --- | --- |
| Digital Devil Story: Megami Tensei |  |

### Mapper 77 (Irem LROG017)

| ROM | Notes |
| --- | --- |
| Napoleon Senki | Reaches the first battle's map |

### Mapper 78 (Jaleco JF-16, Irem)

| ROM | Notes |
| --- | --- |
| Holy Diver | Submapper 3: horizontal or vertical |
| Uchuusen Cosmo Carrier | Submapper 1: one-screen |

### Mappers 79 and 146 (AVE NINA-03/06, Sachen 3015)

Mapper 146 is the same PCB (Sachen 3015 and SA-016), untested for lack of a game with that header.

| ROM | Notes |
| --- | --- |
| Deathbots | Some dumps have a mapper 113 header, which garbles the screen (fixed by `nes20.db`) |
| Double Strike: Aerial Attack Force | |
| Dudes with Attitude | |
| F15 City War | |
| Krazy Kreatures | |
| Mermaids of Atlantis: The Riddle of the Magic Bubble | |
| Puzzle | NINA-03 |
| Tiles of Fate | NINA-03 |
| Trolls on Treasure Island | |
| Ultimate League Soccer | MB-91 |
| Venice Beach Volleyball | MB-91 |

### Mappers 80 and 207 (Taito X1-005)

| ROM | Notes |
| --- | --- |
| Kyonshiizu 2 |  |
| Kyoto Ryuu no Tera Satsujin Jiken |  |
| Kyuukyoku Harikiri Stadium |  |
| Kyuukyoku Harikiri Stadium: '88 Senshu Shin Data Version |  |
| Minelvaton Saga: Ragon no Fukkatsu |  |
| Mirai Shinwa Jarvas |  |
| Taito Grand Prix: Eikou e no License |  |
| Fudou Myouou Den | 207 |

### Mappers 82 and 552 (Taito X1-017)

Locked RAM stays readable, and the chip's IRQ counter isn't emulated: no game uses it. The DB also
lists these four games on 552, dumped with the PRG banks in the chip's order. None was available, so
552 was tested with the 82 dumps reordered, which give the DB's CRCs for 552 and the 82 dumps' video
and audio.

| ROM | Notes |
| --- | --- |
| Kyuukyoku Harikiri Koushien | On its first boot, with an empty save, it stays on a message after the intro ("the tournament has warped"). It starts normally once the save exists (`scripts/test_battery.py`) |
| Kyuukyoku Harikiri Stadium: Heisei Gannen Ban |  |
| Kyuukyoku Harikiri Stadium III |  |
| SD Keiji: Blader |  |

### Mapper 85 (Konami VRC7)

| ROM | Notes |
| --- | --- |
| Lagrange Point | FM sound (see [apu.md](apu.md#expansion-audio)). Played through the name entry, intro and first room. A battle ran from a save state, on the boards too. Saves its license (`scripts/test_battery.py`) |
| Tiny Toon Adventures 2: Montana Land e Youkoso | No sound on its PCB. Played a roller coaster ride: the status bar stays put under the scrolling |
| Mario Bros 14 | Tiny Toon 2 hacked |
| Mortal Kombat V Pro | Reaches a fight |
| Garou Densetsu 2 | Reaches a fight |

### Mapper 86 (Jaleco JF-13)

| ROM | Notes |
| --- | --- |
| Moero!! Pro Yakyuu | No voice samples |

### Mapper 87

| ROM | Notes |
| --- | --- |
| Argus |  |
| Choplifter |  |
| City Connection |  |
| Goonies |  |
| Hyper Olympic (Genteiban!) |  |
| Jajamaru no Daibouken |  |
| Kage no Densetsu |  |
| Ninja Jajamaru-kun |  |
| TwinBee |  |
| Urusei Yatsura: Lum no Wedding Bell |  |

### Mapper 88 (Namco 108, 128 KiB CHR)

| ROM | Notes |
| --- | --- |
| Dragon Spirit: Aratanaru Densetsu |  |
| Namcot Mahjong III: Mahjong Tengoku |  |
| Quinty |  |

### Mapper 89 (Sunsoft-2)

| ROM | Notes |
| --- | --- |
| Tenka no Goikenban: Mito Koumon |  |

### Mapper 90 (J.Y. Company ASIC)

Emulated: what these games use, and the 8 KiB PRG mode with reversed bank numbers. That's the 32, 16
and 8 KiB PRG banks, the CHR modes and the outer bank, the multiplier and the test register, and the
IRQ clocked by PPU A12 rises or by PPU reads, whose clocks are counted once per scanline, at dot
261.

The CHR latch, ROM nametables and extended mirroring come with
[mapper 209](#mapper-209-jy-company-asic-with-rom-nametables), on the same chip. Final Fight 3,
Mortal Kombat II Special and Super Mario World set the bits that turn on ROM nametables or extended
mirroring, which a jumper on these PCBs inhibits.

In the Hummer Team's Aladdin, B jumps and A throws, and the other version swaps them. Start pauses
the games once playing, and Final Fight 3 then hides its sprites.

| ROM | Notes |
| --- | --- |
| Aladdin (Hummer Team) | |
| Aladdin (other version) | |
| Aladdin: The Return of Jaffar | IRQ clocked by PPU reads |
| Aladdin II | |
| Contra Spirits (1996) | |
| Final Fight 3 | 512 KiB outer CHR bank; reads the test register and $5000 |
| Mickey Mania 7 | |
| Mortal Kombat 3: Special 56 Peoples | |
| Mortal Kombat II Special | 8, 4 and 1 KiB CHR banks, 512 KiB outer CHR bank |
| Super Contra 3 | Contra Spirits retitled |
| Super Mario & Sonic 2 (v1.1) | 16 KiB PRG banks |
| Super Mario World | Checks the multiplier at boot. Also another version |
| Tekken 2 | Also another version and the Korean translation |

### Mapper 91 (J.Y. Company JY830623C, EJ-006-1)

The IRQ comes after 64 rises of PPU A12, counted once per scanline as on mapper 90 (submapper 0), or
after a count of CPU cycles loaded at $6006-$6007 (submapper 1, EJ-006-1). The games restart it in
their handler, every 8 scanlines. Submapper 0's outer bank at $8000-$9FFF is only for multicarts,
none of which were tested.

| ROM | Notes |
| --- | --- |
| Dragon Ball Z: Super Butouden 2 | Character select. Also v1.1 |
| Mari Street Fighter III | Fights |
| Mario Rider | Racing |
| Mortal Kombat II | Fights |
| Mortal Kombat III Turbo: 18 People | Fights |
| Street Fighter III (9 Fighter) | Fights. Also 18 Fighter |
| Super Fighter III | Submapper 1, fights |
| Super Mario & Sonic 2 (v1.0) | Black once playing: it shows the nametable at $2800, but the header says horizontal mirroring, where that one is blank. Plays with vertical mirroring |
| Super Mario Kart Rider | Racing |

### Mapper 93 (Sunsoft-2)

The CHR RAM enable bit isn't emulated: both games keep it set.

| ROM | Notes |
| --- | --- |
| Fantasy Zone |  |
| Shanghai |  |

### Mapper 94 (UN1ROM)

| ROM | Notes |
| --- | --- |
| Senjou no Ookami | |

### Mapper 95 (NAMCOT-3425)

| ROM | Notes |
| --- | --- |
| Dragon Buster |  |

### Mapper 97 (Irem TAM-S1)

| ROM | Notes |
| --- | --- |
| Kaiketsu Yancha Maru | |

### Mapper 105 (NES-EVENT)

The cart's DIP switches are fixed at the tournament setting, a time limit of about 6:15. Its title
screen waits for Start on controller 2, the judges', so controller 1's Start presses it too.

| ROM | Notes |
| --- | --- |
| Nintendo World Championships 1990 | Super Mario Bros., and Rad Racer with a copy patched to need 1 coin, up to the time limit and score screen. Tetris wasn't reached |

### Mapper 111 (GTROM)

Saves as mapper 30 does, to up to two pieces of the flash, with or without a battery in the header.

| ROM | Notes |
| --- | --- |
| Anguna: Scourge of the Goblin King | Saved and continued on the PC |
| Project Blue | |

### Mapper 112 (NTDEC)

| ROM | Notes |
| --- | --- |
| Fighting Hero III | 512 KiB CHR: uses $C000 |
| Huang Di | |
| San Guo Zhi: Qun Xiong Zheng Ba | |

### Mapper 113 (HES NTD-8)

HES's PCB for multicarts of NINA-06 games: the register of mapper 79, with two more PRG bank bits, a
CHR bank bit and the mirroring. GoodNES also gives the number to single games, most of which work
with either.

| ROM | Notes |
| --- | --- |
| HES 6-in-1 | |
| Mind Blower Pak (pirate copy) | |
| Total Funpak | |
| AV Hanafuda Club | |
| Mahjong Companion | |
| Metal Fighter (pirate copy) | |
| Othello | |
| Papillion | |
| Rad Racket: Deluxe Tennis II | |
| Side Winder | |
| AV Soccer | Garbled: a mapper 148 game (fixed mirroring) with a mapper 113 header (fixed by `nes20.db`) |
| 16 Mahjong (pirate copy) | Garbled title: a mapper 149 game with a mapper 113 header (fixed by `nes20.db`) |

### Mappers 114 and 115 (Kasheng SFC-02B, and the same with scrambled registers)

Mapper 115 is an MMC3 with an outer CHR bank at `$6001` and, at `$6000`, a 16 or 32 KiB PRG bank
that can replace the MMC3's: Boogerman turns it on for a moment every frame, the Kasheng games at
boot. Super Lion King (v1.1) writes `$6000` at `$6010`-`$6080`, so only A0 picks the register.
Mapper 114 has the same registers, but scrambles which MMC3 register each address reaches and the
bank select index, in another way on submapper 1 (Boogerman), and its IRQ acts like the older MMC3
IRQ: Aladdin shows a gray screen with the newer one.

All reach gameplay with their scripted input.

| ROM | Notes |
| --- | --- |
| Aladdin (Super Game) | 114 |
| Boogerman | 114, submapper 1 |
| Pocahontas | 114 |
| Super Donkey Kong | 114 |
| Super Lion King (v1.0) | 114. Also v1.1 |
| AV Kyuukyoku Mahjong 2 | |
| Bao Qingtian | |
| Garou Densetsu Special | Fights |
| Lei Dian II: Thunderbolt Fighting Plane | |
| Shisen Mahjong 2 | |
| Yu Yu Hakusho Final: Makai Saikyou Retsuden | Fights. Also Zh, which switches its outer CHR bank within frames |

### Mapper 118 (TxSROM)

| ROM | Notes |
| --- | --- |
| Armadillo | |
| Goal! Two | |
| NES Play Action Football | |
| Pro Sport Hockey | |
| Ys III: Wanderers from Ys | |

### Mapper 119 (TQROM)

| ROM | Notes |
| --- | --- |
| High Speed | |
| Pin Bot | |

### Mapper 121 (Kasheng A9711)

An MMC3 with copy protection: writes to `$8003` and `$8001` can replace the PRG banks at
`$A000-$FFFF`, and reads at `$5000-$5FFF` answer from a small table. Each game sets the protection
up at boot, and checks the table. Street Fighter Zero 2 '97, the only game with 512 KiB of CHR ROM,
takes the upper half for the right pattern table (`$1000-$1FFF`), as NESdev says.

Not emulated, as no tested game uses them: the A9713's outer bank at `$5180`, for its 3-in-1
multicart (512 KiB), and a second table that NESdev, quoting FCEUX, says A8 selects. No game writes
or reads `$5000-$5FFF` with A8 set.

All reach gameplay with their scripted input.

| ROM | Notes |
| --- | --- |
| MK 6 | |
| The Panda Prince | |
| Sonic 3D Blast 6 | |
| Street Fighter Zero 2 '97 | Fights |
| The Super Lion King 2 | |
| Super Real Bout 97 | Fights |
| Super Sonic 5 | |
| Ultimate Mortal Kombat 3 | Fights |
| Ultimate Mortal Kombat 4 | Fights |
| Yu Yu Hakusho V 97 | Fights |

### Mappers 133, 143 and 145 (Sachen)

| ROM | Notes |
| --- | --- |
| Jovial Race | Mapper 133 |
| Magical Mathematics | Mapper 143 |
| Sidewinder | Mapper 145 |

### Mappers 138, 139 and 141 (Sachen 8259)

| ROM | Notes |
| --- | --- |
| Silver Eagle | Mapper 138 |
| Hell Fighter | Mapper 139 |
| Q Boy | Mapper 141, unbanked CHR RAM |
| Super Pang | Mapper 141 |

### Mapper 140 (Jaleco JF-11/14)

| ROM | Notes |
| --- | --- |
| Bio Senshi Dan: Increaser Tono Tatakai | |

### Mapper 144 (AGCI 50282)

| ROM | Notes |
| --- | --- |
| Death Race | Some dumps have a mapper 11 header, which shows a blank screen (fixed by `nes20.db`) |

### Mapper 148 (Tengen 800008)

| ROM | Notes |
| --- | --- |
| Soap Panic | Some dumps have a mapper 3 header, which works too |
| Tetris (Tengen) | The same |

### Mapper 149 (Sachen SA-0036)

| ROM | Notes |
| --- | --- |
| 16 Mahjong (pirate copy) | The copy with a mapper 113 header, fixed |

### Mappers 150 and 243 (Sachen 74LS374N)

Shogi Gakuen's solder pad isn't emulated: only that game cares, and it wasn't tested.

The two Lightgun 2-in-1 carts load, but there's no light gun to play them with.

| ROM | Notes |
| --- | --- |
| Strategist | Mapper 150 |
| Honey Peach | Mapper 243 |

### Mapper 154 (NAMCOT-3453)

| ROM | Notes |
| --- | --- |
| Devil Man | Changes the nametable page and the scroll mid-line under the status bar |

### Mapper 156 (DAOU DIS23C01)

NESdev says `$C014`'s bit 1 selects one-screen mirroring, while Mesen ignores it, as NESmite does.
The games only wrote 0 and 1, and Janggun-ui Adeul is the only one that wrote it at all: the others
stay on one screen.

| ROM | Notes |
| --- | --- |
| Buzz & Waldog (prototype) | First 600 frames: its writes match Koko Adventure's |
| Janggun-ui Adeul | |
| Koko Adventure | |
| Metal Force | |

### Mapper 176 (8025: FK23C, Waixing FS005)

An MMC3 inside outer banks, with four more bank registers. As NESdev says, registers decode as
`$E003`, and `$A001`'s RAM configuration and `$5xx3` only exist on the submappers it names. About
ten games make stray writes to `$8002` or `$8003`, which that decoding ignores. Only submappers 0-2
are emulated, as the others' ROMs are too large to load.

All were run for 20,000 frames of random presses on the PC, and reached their menus or gameplay.
None of them uses the CNROM latch (submapper 1) or the UNROM mode: the former follows NESdev and is
untested, and the latter isn't emulated. Most games store three values through `$5000-$5FFF` with
the registers off, as NESdev's protection describes. The PAL Dream Master is refused.

| ROM | Notes |
| --- | --- |
| Spider-Man: Return of the Sinister Six | Submapper 0 |
| Xiao Boshi Jiaoyu Ruanjian Xilie: Zhili Xiao Zhuangyuan | Submapper 0 |
| Xinghe Zhanshi | Submapper 0 |
| Super 9999999-in-1 | Submapper 1, its menu shows 14 games |
| Ba Bao Qizhu (EverQuest) |  |
| Baoxiao Sanguo |  |
| Chaoji Da Fuweng |  |
| Chaoji Dazhanlue |  |
| Chu Han Zhengba: The War Between Chu & Han |  |
| Chu Liu Xiang: Xiang Shuai Chuanqi Zhi Xue Hai Piaoling |  |
| Da Fuweng II: Shanghai Daheng (Shanghai Tycoon) |  |
| Diguo Fengbao: Napoleon's War |  |
| Diguo Shidai (Age of Empires) |  |
| Duo Bao Xiao Yinghao: Guangming Yu An Heian Chuanshuo |  |
| Fengyun: Traitor Legend |  |
| Fengyun: Traitor Legend (other release) | CHR ROM with CHR RAM |
| Gelunbu Maoxianji |  |
| Gelunbu Zhuan | 8 KiB of PRG RAM |
| Jian Wuzhe |  |
| Jidu Shan En Chouji: Le Comte de Monte-Cristo |  |
| Juedai Yingxiong |  |
| Liangshan Yingxiong Zhuan |  |
| Long Hun |  |
| Long Zhi Gu |  |
| Menghuan Zhi Xing IV |  |
| Mofa Men Zhi Yingxiong Wudi |  |
| Moshen Fashi: Demogorgon Monk |  |
| Moyu Yingxiong Chuan: Hero on Devil Lands |  |
| Sangokushi II: Haou no Tairiku | Extended mode |
| Sanguo Zhonglie Zhuan: The Story of Three Kingdoms |  |
| Sanguozhi: Xiongba Tianxia |  |
| Sanguozhi 2: Zhongwen Jiaqiang Ban | Extended mode |
| Shaonian Youxia: Guangming Zhi Shen (Young Chivalry) |  |
| Sheng Doushi |  |
| Shuihu Zhuan: Marsh Outlaws |  |
| Shuma Baolong 4: Shuijing Ban |  |
| Suitang Yanyi |  |
| Xi Chu Bawang |  |
| Xiake Qing: Jingke Ci Qinwang |  |
| Xianjian Shenqu (Space General) |  |
| Yang Jia Jiang: Yang's Troops |  |
| Yinglie Qunxiazhuan |  |
| Zhanguo Qunxiong Zhuan |  |
| Zhanguo Wushuang |  |
| Zhengba Shiji |  |

### Mapper 177 (Hengge)

Run like the mapper 176 games. Submapper 1's CHR RAM mode isn't emulated (no such game was
available), nor speech chips.

| ROM | Notes |
| --- | --- |
| Jingwei Tianhai |  |
| Meiguo Fuhao |  |
| Shanggu Shen Jian |  |
| Subor V8.0 | Title screen, needs its keyboard |
| Wangzi Fuchou Ji |  |
| Xing Zhan Qingyuan |  |
| Xingji Zhengba |  |
| Xuanzhuan Jiansi: Yumao Chuanqi |  |

### Mapper 178 (Waixing FS305, Nanjing)

Run like mapper 176's games. The infrared sensor, speech chip and solder pads of submappers 1-3
aren't emulated, nor the swapped `$4801`/`$4802` of two dumps NESdev thinks are bad (neither was
available).

Da Hanghai VII waits for vblank in a loop of 8 cycles, which divides a Dendy's frame exactly. Every
read landed on the dot that suppresses the flag, so it hung forever on the black screen before its
logo. With the Dendy lines, that suppression is off. Without them, the game boots too.

| ROM | Notes |
| --- | --- |
| Chongwu Da Jiazu: Buluo Fenzheng (Pet Family) |  |
| Chongwu Xiao Jingling II: Pikachu |  |
| Da Hanghai VII | Dendy, see above |
| Sanguo Zhonglie Zhuan: The Story of Three Kingdoms |  |
| Shenghua Weiji: Bio Hazard |  |
| SuborWin 2000 | Desktop and BASIC, needs its keyboard |
| Windows 2000 | Desktop, needs its keyboard |

### Mapper 180 (UNROM, Crazy Climber)

| ROM | Notes |
| --- | --- |
| Crazy Climber | |

### Mapper 184 (Sunsoft-1)

| ROM | Notes |
| --- | --- |
| Atlantis no Nazo |  |
| Kanshakudama Nage Kantarou no Toukaidou Gojuusan Tsugi |  |
| Madoola no Tsubasa |  |

### Mapper 185 (CNROM with copy protection)

| ROM | Notes |
| --- | --- |
| B-Wings | |
| Bird Week | |
| Hayauchi Super Igo | 2 KiB PRG RAM |
| Mighty Bomb Jack (v1.0) | Needs disabled CHR to read as nonzero at $0000 (see [architecture.md](architecture.md#open-bus)) |
| Mighty Bomb Jack (v1.1) | |
| Sansuu 1, 2 and 3 Nen: Keisan Game | |
| Spy Vs Spy | |

### Mapper 189 (TXC and Yoko Soft, 32 KiB PRG banks)

An MMC3 whose PRG banks give way to a 32 KiB bank. The PCBs decode different parts of `$4100-$7FFF`
and take the bank from bits 4-6 or from `A0`-`A1`: TXC's games write bits 4-5 at `$4120`, the Street
Fighter II family at `$4132`, Master Fighter II at `$6132`, and Master Fighter III writes it to both
the address and bits 0-1, at `$6100-$6103`. Like NESdev's generalized definition, NESmite takes
every write to `$4020-$7FFF` and ORs the two nibbles. Mario Fighter III's code sets bit 6 for the
upper half of its 256 KiB.

All reach gameplay with their scripted input.

| ROM | Notes |
| --- | --- |
| Gluk the Thunder Warrior | |
| Mario Fighter III | Fights |
| Master Fighter II | Fights |
| Master Fighter III | Fights |
| Street Fighter II: The World Warrior | Fights. Also Invincibility |
| Super Fighter II' | Fights |
| Thunder Warrior | |

### Mapper 190 (Magic Kid GooGoo)

| ROM | Notes |
| --- | --- |
| Magic Kid Googoo | |

### Mapper 196 (MRCM, the MMC3's A0 rewired)

MRCM's Mario-themed hacks wire `A0` of the MMC3 to another address bit, as copy protection: `A1` on
submapper 1, `A2` on submapper 2. Super Mali (submapper 0) writes `$8C`, `$CC` and `$EC`, and
NESdev's guess of `A1`-`A3` fits it. NESdev says that submappers 0 and 3 switch to the PRG banks of
mapper 189 once `$6000-$7FFF` is written: no game here writes there, nor is any on submapper 3.

All reach gameplay with their scripted input.

| ROM | Notes |
| --- | --- |
| Fight Street VI (8 People) | Submapper 1. Fights. Also 16 People |
| Kokon Eiyuu Den: The Ancient & Modern Heros | Submapper 1. Fights |
| Mali & Lugi Fighting 2 | Submapper 2 |
| Mali Boss | Submapper 2 |
| Super Bros. 10: Kung Fu Mari | Submapper 2 |
| Super Bros. 11: Mario Adventures | Submapper 2 |
| Super Mali: Hero Legends | Submapper 0. Its world map, after the intro |
| Super Mario: Jurassk Park | Submapper 2 |
| Super Mario 14 | Submapper 2 |

### Mapper 197 (MMC3 with 2 and 4 KiB CHR banks)

Hacks of mapper 90 and 91 games with 512 KiB of CHR ROM. The MMC3's CHR outputs reach the ROM from
`A11` up, and it sees PPU `A11` as its `A10`, so each of its banks sets 2 KiB. Its own `A11` is
grounded on submapper 0, tied high on 1 and wired to PPU `A11` on 2, which decides which of its
registers count (NESdev has the tables). Fighter V writes odd values to register 0, which the wiring
rounds down to a 4 KiB bank. No game sets the CHR mode bit (bit 7 of `$8000`), and no tested game is
on submapper 3, which adds an outer PRG bank.

All reach gameplay with their scripted input.

| ROM | Notes |
| --- | --- |
| Fighter V | Fights |
| Mortal Kombat III: 28 People (NT-328) | Submapper 2. Fights. Also Super Special (YY-030) |
| Super Fighter III | Fights. Also FC-28 5027, on submapper 1 |

### Mapper 206 (Namco 108)

| ROM | Notes |
| --- | --- |
| Karnov | |

### Mapper 209 (J.Y. Company ASIC with ROM nametables)

[Mapper 90](#mapper-90-jy-company-asic)'s chip, without the jumper that inhibits ROM nametables and
extended mirroring.

**ROM nametables.** The PPU reads nametables from RAM. So, as on mappers 19 and 68, a nametable in
CHR ROM is copied to one of two read-only pages after nametable RAM. The games turn ROM nametables
on partway down the screen and off in vertical blank, on every frame, but rarely change their pages:
in 2,400 frames, Power Rangers III and Shin Samurai Spirits 2 do so in 3 and 5. The latter's fights
put three nametables in ROM: two show the arena, and the third keeps the menus' page, unseen. So
when more than two pages are wanted, the nametables whose bank registers were written last get the
copies.

**Writes to a ROM nametable** reach the page of nametable RAM that bit 0 of its register picks, as
in Mesen, after a 2018 NESdev forum post ("A note about ROM nametables in Mappers 209/211") that
compared emulators on Tiny Toon Adventures 6. The games here fill a whole nametable that way at some
screen changes. Dropping those writes didn't change their output in 6,000 frames, but a later screen
could show what they wrote.

**The CHR latch** (MMC4-like, bit 7 of `$D003` with 4 KiB CHR banks) is used by Punch-Out throughout
and by Power Rangers' titles. The PPU's latch paths take a fifth more instructions on the PC, so the
PPU takes them only while the latch is on.

All reach gameplay with their scripted input.

| ROM | Notes |
| --- | --- |
| Mighty Morphin Power Rangers III | Fights. CHR latch on the title, ROM nametables in fights |
| Mighty Morphin Power Rangers IV: The Movie | Fights. As III |
| Mike Tyson's Punch-Out!! | Fights. CHR latch |
| Shin Samurai Spirits 2: Haoumaru Jigoku Hen | Fights. ROM nametables. Also a copy whose mapper 90 header `nes20.db` corrects |

### Mapper 210 (Namco 175 / 340)

Cut-down Namco 163s, without the 163's IRQ or sound. Submapper 1 is the 175, with fixed mirroring
and optional PRG RAM, and submapper 2 the 340, without RAM. Family Circuit '91 mirrors its 2 KiB of
RAM across $6000-$7FFF. Splatterhouse keeps writing the 163's nametable registers, which do nothing
here.

| ROM | Notes |
| --- | --- |
| Chibi Maruko-chan: Uki Uki Shopping | Submapper 1 |
| Family Circuit '91 | Submapper 1, saves |
| Famista '91 | Submapper 1, menus only |
| Famista '92 | Menus only |
| Famista '93 | Menus only |
| Famista '94 | Menus only |
| Heisei Tensai Bakabon | Submapper 1 |
| Namco Prism Zone: Dream Master | Menus only |
| Splatterhouse: Wanpaku Graffiti |  |
| Top Striker | Menus only |
| Wagyan Land 2 |  |
| Wagyan Land 3 |  |

### Mapper 211 (J.Y. Company ASIC, extended mirroring)

A duplicate of [mapper 209](#mapper-209-jy-company-asic-with-rom-nametables), from before the chip's
extended mirroring was understood, as NESdev says. These games use only that: with bit 3 of `$D001`,
each nametable takes the page of nametable RAM that bit 0 of its register at `$B000-$B003` picks.

All reach gameplay with their scripted input.

| ROM | Notes |
| --- | --- |
| Donkey Kong Country | |
| Donkey Kong Country 4 | |
| Tiny Toon Adventures 6 | |

### Mapper 212 (BMC Super HiK 300-in-1)

The PCB answers reads at `$6000-$7FFF` with bit 7 the inverse of A4. The Unchained Melody menus hold
a routine that waits for that, but never call it: other dumps may. Start, then A, starts a game from
them.

| ROM | Notes |
| --- | --- |
| 500-in-1: Unchained Melody | |
| 10000000-in-1 Unchained Melody 95 | |
| 999-in-1 (FC999) | |
| Super 4-in-1: Fantasy Gun | |

### Mapper 215 (Sugar Softec UNL-8237)

An MMC3 with 128 or 256 KiB outer banks and mapper 115's PRG override, at `$5000`-`$5001`, and at
`$5007` one of four ways to scramble the MMC3's registers like mapper 114. Most games turn the
override on for a moment every frame. A reset sets the outer bank to the last, so that multicarts
return to their menu: NESdev gives `$xF`. NESmite uses `$FF`, which the menus also write, and which
still finds the menu after a game set 128 KiB outer banks. Two ROMs also write to `$6001` and
`$6007`, where other multicarts have their outer registers: NESmite ignores those. No tested game is
on the later UNL-8237A (submapper 1).

All reach gameplay with their scripted input.

| ROM | Notes |
| --- | --- |
| 2-in-1: Shuang Wang Ji | Both games, and back to the menu on reset |
| 3-in-1 (Super 308) | Boogerman and Double Dragon 3, and back to the menu on reset |
| Bomber Boy | |
| Earthworm Jim 2 | Also another version |
| Golden Card 6-in-1 | 1 MiB. Earthworm Jim 2, Double Dragon 3, Contra Force and Tournament Fighters, and back to the menu on reset |
| Mortal Kombat 3 | Fights |
| Mortal Kombat 3: Extra 60 | Fights |
| Pocahontas 2 | |
| The Super Shinobi | |

### Mappers 227 and 242 (address latches)

The same circuit, except for `A8`: PRG `A19` on 227. Run like mapper 176's games, and the
multicarts' games from their menus. Solder pads aren't emulated, and 227's submapper 2 follows
NESdev, untested for lack of a game. Two findings differ from NESdev:

* **CHR RAM protection:** NESdev protects it in the NROM modes on PCBs without PRG RAM, but Wenzi
  Guangchang + Pailei (242, submapper 0) has none and draws black screens if so. Only 242's
  submapper 0 is spared.
* **ET-113 (640 KiB):** the chip bit only works as NESdev says below `$C000`, which the menu uses to
  look into the first chip. A write from `$C000` up with that bit set (and bit 8 clear) starts a
  game, and locks the first chip until reset, as its games were made for a PCB without the bit and
  leave it clear. This comes from what the 190-in-1 writes: all of its first 20 items start the game
  they name, and this is the only behavior found that makes them do so.

| ROM | Notes |
| --- | --- |
| 150-in-1 Golden 1992 | First 20 menu items launched |
| Baiwan Fuweng |  |
| Grandia |  |
| Grandia Chuanshuo |  |
| Sanxia Wuyi: Yumao Chuanqi |  |
| Shenghua Weiji: Bio Hazard |  |
| Titanic |  |
| Juezhan Taipingyang |  |
| Sanguo Taoyuan Ji: The Story of Three Kingdoms |  |
| Waixing Zhanshi |  |
| Wenzi Guangchang + Pailei | No PRG RAM, and needs its CHR RAM writable |
| Yongzhe Dou Elong VIII (Dragon Quest VIII) |  |
| 1996 Aoyunhui Jingji Ban 24-in-1 | Submapper 1, first 20 menu items launched |
| 1992 Gaishi 190-in-1 Hua Mian Xuan Guan | Submapper 3, 640 KiB, first 20 menu items launched |
| 4-in-1 (CK-001) | Submapper 3, shows a 20-in-1 menu (solder pads aren't emulated) |

### Mapper 228 (Active Enterprises)

The 4-bit RAM said to be at `$4020-$5FFF` isn't emulated: NESdev says neither cart has it, and
Action 52 didn't write there in the runs below.

| ROM | Notes |
| --- | --- |
| Action 52 | Several games from the menu, from chips 0, 1 and 3, and reset. Too large for a 2 MiB flash |
| Cheetahmen II | |

### Mapper 232 (Camerica Quattro)

| ROM | Notes |
| --- | --- |
| Quattro Adventure | |

### Mapper 241 (BxROM without bus conflicts)

The speech chip of some educational carts isn't emulated. None of these were played with a dance mat
or keyboard, and there was nothing to compare them with.

| ROM | Notes |
| --- | --- |
| Educational Computer 2000: 48-in-1 | Stops at its menu with these inputs |
| Espanol de Estudo: 32-in-1 | Likewise |
| GLK Dance | Dance screen |
| Hot Dance 2000 | Dance screen |
| Jixian Tiaowu | Dance screen |
| Kangti Wu Wang | Dance screen |
| Shishang Tiaowutan | Dance screen |
| Silu Chuanqi | First town |

### Mapper 268 (AA6023: Coolboy, MindKids)

An MMC3 inside outer banks. Only submappers 0 and 1 (registers at `$6000` and `$5000`) are told
apart: the later PCBs' DB entries all need more CHR RAM than the pool holds, and what tells
submappers 4 and 5 apart only matters on ROMs too large to load.

Three games need an MMC3's banks to power up as `0, 2, 4, 5, 6, 7, 0, 1`, as Mesen and FCEUX have
them, so all MMC3 PCBs here power up that way. It only changes one frame of Crystalis and of
Gauntlet as they boot.

None of these uses the GNROM-like mode, which is untested, nor the RAM at `$5000-$5FFF`, which isn't
emulated though Dahua Shuihu enables it. The mixed CHR ROM and RAM of `$xxx4` and the "weird" modes
aren't emulated either: no cart is known to use the latter.

No game was played as far as saving, so battery RAM on 241 and 268 is untested beyond a file being
written.

All were tested to their first scenes on the PC, unless noted.

| ROM | Notes |
| --- | --- |
| Chongwu Baobao | To naming the pet, hold A a few frames |
| Dahua Shuihu | Submapper 1 |
| Di Shi Tian | Locks itself to the first 256 KiB, and never asks for more |
| Fengchen Yixialu | Never sets its CHR banks, see above |
| Gardman | |
| Huoyan Shizhe | |
| Luanshi Sanguo | |
| Quan Ba 4 | Writes `$FF` over `$6000-$6004` once locked |
| Saiwai Qixia Zhuan | Never sets its CHR banks, see above |
| Shentan Kenan | |
| Shuihu Xin Zhuan | |
| Wulin Waizhuan | Never sets its CHR banks, see above |
| Wuming Chuanshuo | Stops at its password screen |
| Yuanshi | |
| Yuanshi II | |
| Zhong Zhuang Ji Bing | 768 KiB, stops at its password screen |


## Test ROMs

From [nes_test_roms](https://github.com/christopherpow/nes_test_roms). APU-related ROMs are run by
`scripts/test_roms.py --area apu` and not listed here. Its other areas, `cpu_ppu` and `mappers`, run
a subset of the ROMs below.

| Test | Result |
| --- | --- |
| `blargg_nes_cpu_test5/cpu.nes` | Pass |
| `instr_test-v5/all_instrs.nes` | Pass |
| `cpu_timing_test6/cpu_timing_test.nes` | Pass |
| `instr_timing/instr_timing.nes` | Pass |
| `cpu_interrupts_v2/cpu_interrupts.nes` | Pass |
| `oam_read/oam_read.nes` | Pass |
| `oam_stress/oam_stress.nes` | Pass |
| `cpu_dummy_reads/cpu_dummy_reads.nes` | Pass |
| `cpu_dummy_writes/cpu_dummy_writes_oam.nes` | Pass |
| `cpu_dummy_writes/cpu_dummy_writes_ppumem.nes` | Pass |
| `cpu_exec_space/test_cpu_exec_space_ppuio.nes` | **Fail** (runs code from I/O space) |
| `cpu_exec_space/test_cpu_exec_space_apu.nes` | **Fail** (runs code from I/O space) |
| `cpu_reset/registers.nes` | Pass |
| `cpu_reset/ram_after_reset.nes` | Pass |
| `sprdma_and_dmc_dma/sprdma_and_dmc_dma.nes` | Pass |
| `sprdma_and_dmc_dma/sprdma_and_dmc_dma_512.nes` | Pass |
| `blargg_ppu_tests_2005.09.15b/palette_ram.nes` | Pass |
| `blargg_ppu_tests_2005.09.15b/sprite_ram.nes` | Pass |
| `blargg_ppu_tests_2005.09.15b/vbl_clear_time.nes` | Pass |
| `blargg_ppu_tests_2005.09.15b/vram_access.nes` | Pass |
| `ppu_read_buffer/test_ppu_read_buffer.nes` | Pass |
| `ppu_open_bus/ppu_open_bus.nes` | **Fail** (PPU open bus doesn't decay) |
| `240pee/240pee.nes` | Runs (interactive 240p Test Suite, not judged) |
| `ppu_vbl_nmi/ppu_vbl_nmi.nes` | Pass |
| `vbl_nmi_timing/1.frame_basics.nes` | Pass |
| `vbl_nmi_timing/2.vbl_timing.nes` | Pass |
| `vbl_nmi_timing/3.even_odd_frames.nes` | Pass |
| `vbl_nmi_timing/4.vbl_clear_timing.nes` | Pass |
| `vbl_nmi_timing/5.nmi_suppression.nes` | Pass |
| `vbl_nmi_timing/6.nmi_disable.nes` | Pass |
| `vbl_nmi_timing/7.nmi_timing.nes` | Pass |
| `sprite_hit_tests_2005.10.05/01.basics.nes` | Pass |
| `sprite_hit_tests_2005.10.05/02.alignment.nes` | Pass |
| `sprite_hit_tests_2005.10.05/03.corners.nes` | Pass |
| `sprite_hit_tests_2005.10.05/04.flip.nes` | Pass |
| `sprite_hit_tests_2005.10.05/05.left_clip.nes` | Pass |
| `sprite_hit_tests_2005.10.05/06.right_edge.nes` | Pass |
| `sprite_hit_tests_2005.10.05/07.screen_bottom.nes` | Pass |
| `sprite_hit_tests_2005.10.05/08.double_height.nes` | Pass |
| `sprite_hit_tests_2005.10.05/09.timing_basics.nes` | Pass |
| `sprite_hit_tests_2005.10.05/10.timing_order.nes` | Pass |
| `sprite_hit_tests_2005.10.05/11.edge_timing.nes` | Pass |
| `sprite_overflow_tests/1.Basics.nes` to `5.Emulator.nes` | Pass |
| `mmc3_test_2/rom_singles/1-clocking.nes` to `5-MMC3.nes` | Pass |
| `mmc3_test_2/rom_singles/6-MMC3_alt.nes` | **Fail** (tests the older MMC3 revision) |
| `mmc3_test_2/rom_singles/6-MMC3_alt_submapper4.nes` | Pass |
| `mmc3_test/6-MMC6.nes` | **Fail** (tests MMC6, which its iNES header doesn't give) |
| `mmc3_test/6-MMC6_submapper1.nes` | Pass |
| `mmc3_irq_tests/1.Clocking.nes` to `4.Scanline_timing.nes` | Pass |
| `mmc3_irq_tests/5.MMC3_rev_A.nes` | **Fail** (tests the older MMC3 revision) |
| `mmc3_irq_tests/5.MMC3_rev_A_submapper4.nes` | Pass |
| `mmc3_irq_tests/6.MMC3_rev_B.nes` | Pass |
| `mmc5test_v2/mmc5test.nes` | Renders (interactive CHR bank viewer) |
| `mmc5test/mmc5test.nes` | Split / fill-mode demo, not judged |
| `exram/mmc5exram.nes` | **Fail** (runs code from ExRAM) |

`scripts/patch_test_roms.py` adds the patched copies:

* **`6-MMC3_alt_submapper4.nes` and `5.MMC3_rev_A_submapper4.nes`** are the tests for the older MMC3
  revision, with a NES 2.0 header for submapper 4. Header bytes 7-11 are set to
  `$08 $40 $00 $07 $00` for `6-MMC3_alt`, and to `$08 $40 $00 $07 $07` for `5.MMC3_rev_A`, which has
  8 KiB of CHR RAM.
* **`6-MMC6_submapper1.nes`** is `6-MMC6.nes` with a NES 2.0 header for submapper 1: header bytes
  7-11 are set to `$08 $10 $00 $07 $00`.
