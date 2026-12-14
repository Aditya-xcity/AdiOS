# Melody sources, licences and rights (research record)

Purpose: decide what melody data AdiOS may bundle. Nothing here is legal advice. **Public GitHub code does not by itself grant any right to the underlying music**: a licence on a repository covers its code (and perhaps the author's transcription), not the composition. Findings are limited to what was actually fetched; gaps are listed.

Date of research: 2026-12-12. Repositories were read on their default branch (`master`) via the GitHub web UI and raw files.

## 1. Repositories requested

| Repository | Licence found | What the repo says about melody sources |
|---|---|---|
| [robsoncouto/arduino-songs](https://github.com/robsoncouto/arduino-songs) | **No LICENSE file** (`/blob/master/LICENSE` and raw LICENSE both 404). The README "Copyright" section says: "Every sketch here has been written by myself, although based on scores I found online or books I own." and "You can use the sketches for anything, I only kindly ask that you give credit if you use these codes on a tutorial, video, example, etc." ([README](https://raw.githubusercontent.com/robsoncouto/arduino-songs/master/README.md)) | Transcriptions of scores "I found online or books I own"; links to scores are in the files "when possible". The one file read (`starwars/starwars.ino`) has no score link. No statement about song copyright. 41 song folders (Star Wars, Super Mario Bros, Tetris, Harry Potter, Nokia, Pacman, Zelda, Game of Thrones, Fur Elise, Ode to Joy, Greensleeves, Happy Birthday, ...). |
| [hibit-dev/buzzer](https://github.com/hibit-dev/buzzer) | **MIT**, "Copyright (c) 2022 HiBit" ([LICENSE](https://github.com/hibit-dev/buzzer/blob/master/LICENSE)) | README names no composers or sources. Source headers read "Copyright (c) 2022/2024 HiBit". 52 melody folders (games, movies, other, popular songs, incl. Harry Potter, Pirates of the Caribbean, Nokia, Mario, Tetris, Happy Birthday). The MIT text covers "the Software"; neither LICENSE nor README says whether the melody data is covered or whether any song has another rights holder. |
| [bhaskatripathi/Indian_national_anthem](https://github.com/bhaskatripathi/Indian_national_anthem) | **No LICENSE file** (404). The sketch contains "Copyright(c)- Bhaskar Tripathi" with no licence terms. | The README says it is the author's own approximation by a "part time flute player" ("notes are not very refined"). No sources, no legal or etiquette statement. Project page: [Hackster](https://hackster.io/bhaskar-tripathi/india-s-national-anthem-played-on-a-piezo-buzzer-894cfa). |

Not verified: the other ~40 folders in robsoncouto, 50 of 52 in hibit-dev, `pitches.h` of either, the HiBit blog post, repository histories.

Format notes (useful for our own engine): both families use pitch + duration pairs; robsoncouto uses a tempo and signed note divisors (negative = dotted), hibit uses divisors of a fixed 1000 ms with a 30% gap.

## 2. Other searches (GitHub / web), results not verified beyond the listing

| Item | Result |
|---|---|
| Doraemon theme | No Arduino/GitHub project found in two searches. Nothing to record. |
| Saare Jahan Se Achha | No Arduino buzzer project found. |
| Jana Gana Mana | Only the Tripathi repository above (and its Hackster page). |
| Other collections seen in results (not opened, **licences unknown**) | [42Bots/ArduinoTunes](https://github.com/42Bots/ArduinoTunes), [AbhishekGhosh/Arduino-Buzzer-Tone-Codes](https://awesome.ecosyste.ms/projects/github.com%2FAbhishekGhosh%2FArduino-Buzzer-Tone-Codes), [veendysuseno/Arduino-Music-Player](https://github.com/veendysuseno/Arduino-Music-Player), [Ralphak/Arduino-Serial-Music-Player](https://github.com/Ralphak/Arduino-Serial-Music-Player) (says it is based on robsoncouto's player), [xitanggg Pirates of the Caribbean](https://awesome.ecosyste.ms/projects/github.com%2Fxitanggg%2F-pirates-of-the-caribbean-theme-song), [CDNievas/playArduino](https://github.com/CDNievas/playArduino). |
| Arduino's own tutorial | [Play a melody with tone()](https://arduino.cc/en/Tutorial/Tone): technique reference only. |

## 3. Status of the underlying compositions (from search results; verify before relying)

| Melody | What the sources say | Policy |
|---|---|---|
| Nokia tune | Derived from Francisco Tarrega's *Gran Vals* (1902; Tarrega d. 1909). Composition is described as public domain; one Microsoft blog post says the Nokia extract is also a registered sound trademark in some countries (unverified). Sources: [IMSLP](https://imslp.org/wiki/Gran_vals_(T%C3%A1rrega,_Francisco)), [Wikipedia](https://en.wikipedia.org/wiki/Nokia_tune), [Windows blog](https://blogs.windows.com/devices/2009/01/21/history-of-nokia-part-3-grand-valse/). | Possible later as "Gran Vals (Tarrega)" from our own transcription; do not label it Nokia. |
| Tetris theme | Based on the Russian folk song *Korobeiniki*; sellers list the tune as public domain, but one source says The Tetris Company holds a trademark on the specific 1989 Game Boy arrangement ([RouteNote](https://routenote.com/radar/what-is-the-tetris-theme-song-the-russian-original-explained/), [Wikipedia](https://en.wikipedia.org/wiki/Korobeiniki)). Sources are blogs/forums, not legal authorities. | Possible only as "Korobeiniki" from our own transcription of the folk tune; not the Tetris arrangement. |
| Super Mario, Harry Potter, Pirates of the Caribbean, Doraemon, film songs | Modern copyrighted works by identifiable rights holders; no permission found. | **Not bundled.** User-supplied files only. |
| Classical / traditional (e.g. Ode to Joy, Fur Elise, Greensleeves, Twinkle) | Compositions by long-dead composers or traditional; arrangements and *transcriptions* of a particular edition can still be copyrighted. | Candidate for bundling **only** from our own transcription of a public-domain score, with source recorded. |
| Jana Gana Mana | Words and music by Rabindranath Tagore (d. 1941). The search found **no authoritative statement** on playing time or on performing the anthem in entertainment contexts. A claimed 52-second official duration was **not found** in the results, so it is not used. The searches did mention the [Prevention of Insults to National Honour Act, 1971](https://www.indiacode.nic.in/bitstream/123456789/1578/1/aA1971-69.pdf) (Section 3 penalises preventing the singing of the anthem or disturbing an assembly singing it) and an MHA [national symbols page](https://www.mha.gov.in/en/documents/national-flag-emblem-anthem?page=0); their contents were not read. A 2026 amending Bill is mentioned in results with conflicting enactment status. | Keep **separate** from any entertainment list. Do not copy the Tripathi note array (unlicensed, author claims copyright, self-described as unrefined). Do not implement until the official notation, duration and usage rules have been read from primary government sources. No looping, no sound effects. |
| Saare Jahan Se Achha | Poem by Muhammad Iqbal (d. 1938); the widely heard tune is a later arrangement whose rights were not researched. | Not bundled; research needed. |

## 4. Policy adopted for AdiOS

1. **Bundled firmware melodies:** only (a) original test jingles written for this project, or (b) public-domain tunes transcribed by us from a cited public-domain score. Each gets a row here (title, composer, score source, our transcription date).
2. **No** bundled copies from the repositories above, even where code is MIT, because their melody data has no stated rights for the underlying music and several are modern copyrighted works.
3. **User-provided melody files** (host or EEPROM) are supported later without bundling: the Arduino parses the file; the host supplies bytes only.
4. Attribution: if any structure or table is adapted from MIT-licensed code, the licence text and copyright line are reproduced. robsoncouto's request for credit is honoured if its format is reused (our own format is planned instead).
5. The national anthem is out of scope until the primary-source questions above are answered.


## 5. Built-in song library (implemented 2026-12-12)

Only these are bundled (kernel/songs.cpp, 5 melodies in flash, about 230 bytes of note data):

| ID | Name | Composition | Rights basis | Our data |
|---|---|---|---|---|
| 1 | Twinkle | Traditional children's tune | Anonymous French tune "Ah! vous dirai-je, maman", first published 1761 ([Wikipedia](https://en.wikipedia.org/wiki/Ah!_vous_dirai-je,_maman)); public domain by age (no source states its status directly; more than 260 years old). Checked 2026-12-14 | transcribed by us from the well-known melody |
| 2 | Ode Joy | Beethoven, Symphony No. 9, 4th movement, 1824 | Composer died 1827. Score pages: [IMSLP, Symphony No. 9 Op. 125](https://imslp.org/wiki/Symphony_No.9,_Op.125_(Beethoven,_Ludwig_van)); IMSLP notes that later editions may carry their own rights. A public-domain typeset of the theme: [Mutopia ode-a4.pdf](https://sca.uwaterloo.ca/Mutopia/ftp/BeethovenLv/ode/ode-a4.pdf) | main theme twice, our transcription |
| 3 | FurElise | Beethoven, Bagatelle in A minor, WoO 59, composed c. 1810, first published 1867 | [IMSLP, WoO 59](https://imslp.org/wiki/F%FCr_Elise,_WoO_59_(Beethoven,_Ludwig_van)) lists 19th/early-20th-century editions; modern arrangements and a 2006 transcription listed there may still be protected and are **not used** | opening theme only, our transcription |
| 4 | Jingle | "Jingle Bells" (originally "One Horse Open Sleigh"), James Lord Pierpont, copyrighted 1857 | Pierpont lived 1822 to 1893. Listed as public domain by [Project Gutenberg](https://www.gutenberg.org/ebooks/10535) and [Hymnary](https://hymnary.org/text/dashing_through_the_snow?extended=true); also [IMSLP](https://imslp.org/wiki/The_One_Horse_Open_Sleigh_(Pierpont%2C_James)). Checked 2026-12-14. Newer arrangements and editions may be protected and are not used | refrain, our transcription |
| 5 | AdiOS | Original jingle, 17 notes | Written for this project | original |
| (6) | TEST | three notes of 400 ms | Exists only in debug builds, for the timing tests | original |

**Summary (2026-12-14):** every compositional work bundled is in the public domain (composers died 1827 and 1893, or the tune is traditional) or is original to this project; the note data are our own transcriptions, not copied from any edition. This is not legal advice. **Important caveat:** the note data were written from knowledge of the standard melodies, with simplified rhythms. They were **not compared against the scans linked above**. Automated checks only confirm internal consistency (pitches in range, every bar line is hit, each tune ends on its tonic, opening notes match an independent list); whether they sound right is a **listening check that the user has not done yet**.

None of the GitHub repositories from section 1 was used, copied or adapted. No melody that is a modern copyrighted work (Doraemon, Harry Potter, Super Mario, Tetris arrangement, Nokia sound mark, film songs) is bundled.

### Jana Gana Mana and Saare Jahan Se Achha
Still **not bundled**. A second attempt to read the official sources (Ministry of Home Affairs national-symbols page, the Prevention of Insults to National Honour Act 1971 on indiacode.nic.in, and a PIB factsheet) failed: all three returned HTTP 403 to the automated fetcher, so no primary text was read. The playing time, who may arrange or perform it, and rules about instrumental or entertainment use are therefore **unverified**. When the user can open those pages in a browser, the relevant facts can be recorded here and a decision made; the anthem would then live in its own command, separate from `song`, without looping or effects.

### User-supplied melodies (design)
The note format is one byte per note (see kernel/music_core.h). A host song file would be a tempo byte followed by note bytes; `song play host:/songs/demo.song` would have the Arduino request those bytes from the bridge, validate them (pitch <= 30, bounded length) and play them through the same task. The laptop supplies raw bytes only; all timing stays on the Arduino. Not implemented.
