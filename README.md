# ITCH 5.0 Feed Handler (C++)

A market-data feed handler for **Nasdaq TotalView-ITCH 5.0**, written in C++17. It reads Nasdaq's binary message stream, decodes every message, and rebuilds **Nasdaq's full order book for every stock** (all ~8,900 of them) by applying the exchange's events one by one. It also checks that book for correctness while it runs.

A feed handler does **not** match orders. The exchange has already done that. The handler only applies what the exchange broadcasts (Add, Execute, Cancel, Delete, Replace) to its own copy of the book, the same way you can follow a chess game from a broadcast of its moves. The companion project, [Order-Book](https://github.com/Phoenix3108/Order-Book), is the other side: the matching engine.

> **Status: in progress.** Decoding, the per-stock book, the running correctness checks and a **full trading day (268.7 M messages, 0 errors)** are done and tested on real data. An `mmap` reader is done too (full day in ~2 min, ~2.2 M msgs/s). Still to come: where the time goes inside the book, and UDP replay with gap detection. See [Roadmap](#roadmap).

---

## Results (real Nasdaq data, sample day 30 Dec 2019)

### Full trading day

Run: `zcat 12302019.NASDAQ_ITCH50.gz | ./book -`, 03:04 → 20:05 New York time.

| What | Result |
| --- | --- |
| Messages | **268,744,780** |
| Errors (unknown ID / too many shares / duplicate ID / level missing) | **0 / 0 / 0 / 0** |
| Book crossed while the stock was trading, checked after every message | **0** |
| Trading-state changes | 68 on 19 stocks; 22 reopened with a crossed book, cleared by the reopening (642 messages while clearing) |
| Peak live orders / price levels | **1,833,312 / 763,907** (15:30) |
| Book after End of Messages (20:05) | **empty**: 0 orders, 0 levels, both layers agree |
| Wall time, decompressed file + `mmap` (WSL2 laptop, median of 3) | **124 s ≈ 2.17 M msgs/s ≈ 461 ns/msg** end to end |
| Wall time, `zcat` pipe (no file on disk) | 154 s ≈ 1.74 M msgs/s |

Ending with an empty book is the strongest single check: Nasdaq removes every order by the end of the day, so one misapplied Add, Execute, Cancel, Delete or Replace anywhere in 268.7 M messages would leave a stray order, stray shares on a level, or an error.

### Pre-market slice

The first 200 MB of the same day: **6,313,572 messages**, 03:04:32 → 09:29:34 (ending just before the 09:30 open). Used for development and reader timing.

| What | Result |
| --- | --- |
| Messages decoded | 6,313,572 (16 message types) |
| Order references | every Execute/Cancel/Delete/Replace points at a live order (0 unknown); 2,686,674 IDs added = A + F + U exactly (no ID ever reused) |
| Live orders at 09:29:34 | **387,289** (peak 387,299) across **8,885 stocks** and **231,851 price levels** |
| Book consistency | shares in the order map = shares on the price levels = **148,865,510**; **0** errors of 4 kinds |
| Crossed books while a stock was trading | **0**, checked after **every one** of the 6.3 M messages |
| Crossed books at 09:29:34 | 2 (MKD, PNRL), both halted, so real, not a bug (see Findings) |
| Reading speed (stream, reused buffer) | **34.5 ns/msg** (29 M msgs/s); load whole file + walk: **23.8 ns/msg** (42 M msgs/s) |

---

## How ITCH works (the parts this project needs)

**Framing.** The file is one long stream of messages. Each message is a **2-byte big-endian length** followed by the message body. The first body byte is the **message type** (a letter), so the next message starts at `pos + 2 + length`.

**Big-endian numbers.** Multi-byte numbers are stored most significant byte first, decoded with `value = value * 256 + byte`. Bytes are read as `unsigned char`, because `char` is signed and a byte like `0xC8` would otherwise become negative.

**Common header.** Every message has the **stock locate** (2 bytes at offset 1: a small number standing for the stock, assigned by the Stock Directory message at the start of the day) and a **timestamp** (6 bytes at offset 5: nanoseconds since midnight).

**Messages used** (offsets counted from the type byte; prices have 4 implied decimals, so 162.46 is stored as 1,624,600):

| Type | Name | Size | What it does to the book |
| --- | --- | --- | --- |
| `A` | Add Order | 36 B | new resting order: ID, side, shares, stock, price |
| `F` | Add Order with MPID | 40 B | same as `A` plus the market participant's ID |
| `E` | Order Executed | 31 B | subtract executed shares; remove the order at 0 |
| `C` | Order Executed With Price | 36 B | same as `E` (trade at a different price) |
| `X` | Order Cancel | 23 B | subtract cancelled shares |
| `D` | Order Delete | 19 B | remove the order completely |
| `U` | Order Replace | 35 B | remove old order; add a new ID with new shares and price, keeping stock and side |
| `R` | Stock Directory | 39 B | locate → stock name, authenticity (`P` real / `T` test) |
| `S` | System Event | 12 B | start/end of messages, system hours, market hours |
| `H` | Stock Trading Action | 25 B | trading state: `T` trading, `H` halted, `P` paused, `Q` quotes only; 4-letter reason |

Execute, Cancel and Delete carry the **amount to subtract**, not what is left. Add and Replace carry a **fresh size**.

---

## Design

The book is kept in two layers that must always agree.

**Layer 1: the order map.** `std::unordered_map<uint64, Order>` from order ID to `{locate, side, price, remaining shares}`. Only Add messages carry side and price; later messages refer back by ID, so a fast ID lookup is required. Up to ~1.83 million live orders during the full day.

**Layer 2: price levels per stock.** For each stock, bids and asks are `std::map<price, total shares>`. The map is sorted, so the **best ask = `begin()`** and the **best bid = `rbegin()`**. Books are stored in a `std::vector` of 65,536 entries indexed directly by the 2-byte locate, so there's no hashing and no name comparison.

**Why a `std::map` and not a flat array indexed by price** (which the order book project uses)? There, one book has prices in a small fixed range (about 0.8 MB per side). Here, ITCH prices are dollars × 10,000, so a single stock's range runs into the millions or billions. Even a 2-million-entry array is 16 MB per side, or about **285 GB for all stocks**, almost all of it empty. The real data has only ~26 price levels per stock on average in the pre-market slice (~760,000 levels across all stocks at the busiest point of the day), which the map stores directly.

**Reading.** A file is read with **`mmap`**: the OS maps the whole file into the program's memory and the loop walks it with a position (`pos += 2 + length`), so there are no `read()` calls and no copies; each message is decoded straight from the mapped bytes. Standard input (`-`) can't be mapped (a pipe has no size and can't be revisited), so it uses `std::cin` with one reused 65,536-byte buffer; this lets the full day be streamed straight out of `zcat` without an 8.25 GB file on disk. Both paths give byte-identical output. The decoders take a `const char*`, so they work on either.

---

## Correctness checks

A rebuilt book can be wrong without any error being visible, so every run checks it in several independent ways:

1. **Error counters** (should be 0): unknown ID, executing/cancelling more shares than an order has, an Add for an ID that already exists, and taking shares from a price level that doesn't have them.
2. **The two layers agree.** Total shares in the order map = total shares on all price levels.
3. **Never crossed while trading, checked after every message.** On a real exchange, a stock's best bid can never reach its best ask while it is trading, because the exchange would have matched them first. So a crossed book in the copy usually means a ghost level or a wrong price. One message can only change **its own** stock's book, so the check costs one look per message, not one per stock per message (≈56 billion on the slice alone). A book that crosses and then gets "repaired" by later messages would pass an end-of-run check but is caught here.
4. **Context.** Halted stocks are allowed to cross (nothing matches while halted), so crossed books are counted as errors only in state `T`. A stock that **resumes** trading while crossed is reported, and its next messages are counted separately as "clearing" until the book uncrosses (Nasdaq's reopening auction removes the cross). Every real change of trading state is printed.
5. **The day must end empty.** After End of Messages, the full-day run must have 0 live orders and 0 price levels.
6. **Hand-built test streams** (`tools/`) with known answers:
   - `make_trace.py`: an 8-step order story (add, partial execute, cancel, delete, replace) with the final book worked out by hand.
   - `make_trace_live.py`: a timed morning for one stock that crosses while trading, gets halted, crosses while halted and resumes while still crossed.

   The handler was also checked against a deliberately bad stream (expected error counts) and a 200,000-message random stream whose final book was computed independently.

---

## Findings from the data

### Through the full day

A snapshot shows the book just before the first message at or after that time. "Messages" and "executions" count the 30 minutes before it.

| Time | Messages | Live orders | Levels | Executions |
| --- | ---: | ---: | ---: | ---: |
| 09:00 | 533,942 | 78,554 | 56,911 | 5,996 |
| 09:30 | 2,491,517 | 414,434 | 255,863 | 11,789 |
| 10:00 | 32,817,244 | 1,663,112 | 714,068 | 642,032 |
| 10:30 | 30,928,395 | 1,722,657 | 732,921 | 541,956 |
| 13:00 | 14,043,873 | 1,789,421 | 756,278 | 315,742 |
| 15:30 | 15,766,419 | 1,833,312 | 763,907 | 425,583 |
| 16:00 | 30,202,020 | 1,758,807 | 724,322 | 1,014,185 |
| 16:30 | 2,201,038 | 150,680 | 94,747 | 7,474 |
| 18:30 | 157,762 | 55,104 | 42,334 | 431 |
| 20:00 | 38,677 | 51,200 | 39,358 | 521 |

- **96.5% of messages arrive in regular hours** (09:30–16:00: 259.2 M). Pre-market is 6.7 M (2.5%), after-hours 2.8 M.
- **The open and the close are the rush.** The first and last half hours carry 32.8 M and 30.2 M messages, more than twice a midday half hour (14.0 M). The busiest half hour averages ~18,200 msgs/s; the handler runs ~95× faster than that (bursts within one second are much higher, still to be measured).
- **The closing cross:** 1.01 M executions in the last half hour.
- **Day orders expire at the close.** Live orders climb from 78 K at 09:00 to ~1.7–1.8 M and stay there all day; 91% are gone by 16:30, the rest leave in steps until the book is empty at 20:05.
- **Halts:** most state changes are Limit Up-Limit Down volatility pauses (`LUDP`, usually 5 minutes). WKEY paused 5 times and MKD 6 times. Every crossed-at-resume follows a pause or an IPO release, so the cross is real and is removed by Nasdaq's reopening auction, not a bug in this handler.

### Pre-market

- **The book fills up in the last half hour.** ARGX had no orders at 04:00 (orders start with system hours at exactly 04:00:00) and only ~2–11 price levels per side all morning. By 09:29:34 it had 22 bid and 19 ask levels. Its spread was 0.35 / 0.38 / 0.26 / 0.34 / 0.35 at 5:00–9:00 and **0.24** at 09:29:34 (best bid 162.46 × 422, best ask 162.70 × 108).
- **Crossed books were real halts.** At 09:29:34, MKD (bid 12.00 / ask 5.38) and PNRL (bid 1.44 / ask 1.30) were crossed. Both are real securities (`P`), in state `H` (halted) from their very first state message. Halted stocks accept and show orders but don't match them, so the crossed book is correct. The full day explains MKD: it was a **halted IPO**, released for quotation at 10:35 (`IPOQ`) and trading from 10:45. PNRL stayed halted all day.
- **Trading states barely change pre-market.** Of 8,901 `H` messages, 8,898 are start-of-day states. The only real changes: two Nasdaq test symbols (ZWZZT, ZJZZT) halted with reason `IPO1`, and DPW halted at 07:01:38.
- **Busiest stocks pre-market** (order messages): UN 183,036 · RIO 150,103 · QQQ 123,626 · TQQQ 111,096 · DEO 100,558 · BUD 99,388 · SAP 98,739 · NVS 98,508 · PHG 89,486 · AZN 86,061. Mostly European companies' US listings, plausibly because US pre-market overlaps European trading hours (not proven).
- **Message mix:** A 2,087,204 · D 1,994,883 · I 846,070 · X 510,050 · F 310,353 · U 289,117 · L 215,087 · E 27,880 · R 8,906 · H 8,901 · Y 8,897 · P 6,217 · K 3 · S 2 · C 1 · V 1. Roughly 1 order in 100 trades.

---

## Performance (so far)

**Reading only, no book work:** real 200 MB slice, median of 5 alternating runs after a warm-up pass, checksum verified, nothing printed inside the timed part.

| Reader | ns / message | messages / s |
| --- | --- | --- |
| `std::ifstream`, new vector per message | 47.96 | 20.8 M |
| `std::ifstream`, one reused buffer | 34.5 | 29.0 M |
| Load whole file (16.6) + walk in memory (7.2) | 23.8 | 42 M |

The stream loop pays for two `read` calls per message (state checks, a copy out of the stream's internal buffer, position updates). Walking memory is plain array reads front to back, which the hardware prefetcher handles well. Most of the load-and-walk cost is the load itself: zero-filling and copying 200 MB, and the OS handing out fresh memory pages.

**End to end, full day, with the book** (268,744,780 messages, 8,251,407,909 bytes). First, where the 2 m 34 s of the `zcat` pipe went:

| Run | real | user | sys |
| --- | --- | --- | --- |
| `zcat` alone, writing the decompressed file | 1 m 08 s | 59.6 s | 8.1 s |
| `book` alone, stream reader, decompressed file | 2 m 26 s | 2 m 23 s | 1.9 s |
| `zcat \| book -` (both together, two cores) | 2 m 34 s | 3 m 23 s | 15 s |

So the **book is the bottleneck**, not decompression: the pipe run is barely slower than `book` alone, and `zcat` spends half its time waiting for `book` to take more data. `book` is CPU-bound on one core (user ≈ real).

**`mmap` vs stream reader**, same decompressed file, 3 alternating rounds:

| Reader | runs (real) | median | ns / msg | msgs / s |
| --- | --- | --- | --- | --- |
| `std::ifstream` stream, reused buffer | 143.6 / 139.6 / 144.3 s | 143.6 s | 534 | 1.87 M |
| `mmap` | 124.0 / 121.2 / 126.8 s | **124.0 s** | **461** | **2.17 M** |

`mmap` is ~20 s (~14%) faster and the ranges don't overlap. The saving is ~73 ns per message, about twice what the reader-only benchmark on the 200 MB slice suggested (34.5 ns): on the 8.25 GB file every byte went through two copies (OS cache → stream buffer → message buffer) on data that is no longer in the CPU caches, so reading cost more than on the small, hot slice. A share estimated on a different workload is not the share on this one (Amdahl's law: speeding up a part only helps by that part's share of the total).

`user` dropped ~24 s (no stream calls, no copies) while `sys` **rose** from 1.9 s to 4.3 s. With the stream, the OS copies ~8 KB per `read()` into the same few buffer pages, which are mapped once. With `mmap` nothing is copied, but every new 4 KB page of the file is mapped into the program on first touch, about 2 million **page faults** at ~1–2 µs each. Cheaper overall, not free.

Even with `mmap`, reading is now a small part of the ~461 ns per message; the rest is the book itself (hash map with up to 1.8 M live orders, per-stock `std::map` levels, the crossed check). Measuring that split is next.

**Machine:** laptop, 14 cores / 28 threads, L2 2 MiB per core, L3 33 MiB. WSL2 Ubuntu 24.04, g++ 13.3, `-O2`. WSL on a laptop is not a quiet benchmarking machine, so treat absolute numbers as approximate. Comparisons were always run back-to-back and alternating.

---

## Build and run

```bash
# build (no CMake yet)
g++ -std=c++17 -O2 -Wall -Wextra -o book         src/book.cpp
g++ -std=c++17 -O2 -Wall -Wextra -o count_types  src/count_types.cpp
g++ -std=c++17 -O2 -Wall -Wextra -o decode       src/decode.cpp
g++ -std=c++17 -O2 -Wall -Wextra -o bench_reader src/bench_reader.cpp

# data: Nasdaq's free sample day (not in this repo)
#   https://emi.nasdaq.com/ITCH/Nasdaq%20ITCH/12302019.NASDAQ_ITCH50.gz
#   3,524,013,057 bytes, md5 23514ef98821448a3f8f4c5b4095f3f5
zcat 12302019.NASDAQ_ITCH50.gz | head -c 200M > slice200M.bin

# rebuild the book; optional second argument = stock to show (default ARGX)
./book slice200M.bin
./book slice200M.bin AZN

# full day, streamed (no 8.25 GB file on disk); "-" = read standard input
time (zcat 12302019.NASDAQ_ITCH50.gz | ./book -) > fullday.txt

# full day from a decompressed file (read with mmap; fastest)
zcat 12302019.NASDAQ_ITCH50.gz > full.bin
time ./book full.bin > fullday.txt

# hand-built test streams
python3 tools/make_trace.py trace.bin            && ./book trace.bin TEST
python3 tools/make_trace_live.py trace_live.bin  && ./book trace_live.bin TEST
```

| Program | What it does |
| --- | --- |
| `src/book.cpp` | rebuilds the per-stock book from a file (`mmap`) or stdin (`-`), runs all checks, prints a snapshot every 30 minutes (04:00–20:00: one stock's top of book, messages, live orders, levels, executions), trading-state changes, and the stock's top 5 levels at the end |
| `src/itch.h` | message structs and decoders (`readBE`, A/F/E/C/X/D/U/R) |
| `src/count_types.cpp` | counts messages per type |
| `src/decode.cpp` | exploration tool: decodes messages, checks order references, per-stock counts, top 10 |
| `src/bench_reader.cpp` | reader timing (three versions above) |
| `tools/*.py` | generate small ITCH files with known answers |

---

## Roadmap

- [x] Read and frame the binary stream; count message types
- [x] Decode Add / Add-MPID / Execute / Execute-with-price / Cancel / Delete / Replace / Stock Directory / System Event / Trading Action
- [x] Reader timing: stream vs reused buffer vs load + walk
- [x] Order map (layer 1): 387,289 live orders, 0 errors
- [x] Price levels per stock (layer 2): layers agree, best bid/ask, spread
- [x] Correctness checks while running: crossed-while-trading after every message, trading-state changes, snapshots through the morning
- [x] Full trading day (≈3.5 GB compressed, streamed through `zcat`): 268.7 M messages, 0 errors, empty book at the end, live orders and levels through the day
- [x] `mmap` reader: full day 124 s (~2.17 M msgs/s, 461 ns/msg) vs 144 s with the stream reader; book (not `zcat`) is the bottleneck
- [ ] Where the time goes inside the book (order map vs price levels vs checks)
- [ ] Faster price-level structure, only if the measurements say so
- [ ] UDP replay: a fake exchange sends MoldUDP64 packets on localhost; sequence numbers, gap detection; the book must match the file-based run
- [ ] Automated test script for the hand-built streams