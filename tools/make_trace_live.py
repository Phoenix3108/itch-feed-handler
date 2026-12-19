# make_trace_live.py - writes trace_live.bin: a small morning for stock TEST with real
# timestamps and trading-state (H) changes, to test the checks that run *while* reading.
# Usage: python3 make_trace_live.py ~/itch-data/trace_live.bin
import sys

def be(value, size):                      # big-endian bytes, like readBE in reverse
    return value.to_bytes(size, "big")

def at(h, m):                             # time of day -> nanoseconds since midnight
    return (h * 3600 + m * 60) * 1_000_000_000

def header(msg_type, ts, locate=5):       # type, locate, tracking, 6-byte timestamp
    return msg_type.encode() + be(locate, 2) + be(0, 2) + be(ts, 6)

def frame(body):                          # 2-byte length in front of every message
    return be(len(body), 2) + body

stock = b"TEST    "
def directory(ts):  return (header("R", ts) + stock + b"Q" + b" " + be(100, 4) + b"N" + b"C" + b"Z "
                            + b"P" + b"N" + b" " + b"1" + b"N" + be(0, 4) + b"N")
def state(ts, s, reason):                return header("H", ts) + stock + s + b" " + reason
def add(ts, order_id, side, shares, price): return header("A", ts) + be(order_id, 8) + side + be(shares, 4) + stock + be(price, 4)
def execute(ts, order_id, shares):       return header("E", ts) + be(order_id, 8) + be(shares, 4) + be(1, 8)
def delete(ts, order_id):                return header("D", ts) + be(order_id, 8)

messages = [
    directory(at(3, 5)),                     #  1. 03:05 R TEST
    state(at(3, 6), b"T", b"    "),          #  2. 03:06 H TEST -> T (first state, not a change)
    add(at(4, 0), 1, b"B", 100, 100000),     #  3. 04:00 A #1 BUY 100 @ 10.00
    add(at(4, 1), 2, b"S", 100, 101000),     #  4. 04:01 A #2 SELL 100 @ 10.10
    add(at(5, 30), 3, b"B", 50, 100500),     #  5. 05:30 A #3 BUY 50 @ 10.05
    add(at(6, 0), 4, b"B", 30, 102000),      #  6. 06:00 A #4 BUY 30 @ 10.20  <- crosses while trading!
    delete(at(6, 10), 4),                    #  7. 06:10 D #4                 <- "fixed" again
    state(at(7, 30), b"H", b"T1  "),         #  8. 07:30 H TEST -> H (halted)
    add(at(7, 31), 5, b"B", 40, 101500),     #  9. 07:31 A #5 BUY 40 @ 10.15  <- crosses, but halted: allowed
    state(at(8, 0), b"Q", b"T1  "),          # 10. 08:00 H TEST -> Q (quotes only)
    state(at(8, 30), b"T", b"    "),         # 11. 08:30 H TEST -> T (resumes while still crossed!)
    execute(at(8, 31), 2, 100),              # 12. 08:31 E #2, 100 shares -> no asks left
    add(at(9, 15), 6, b"S", 70, 103000),     # 13. 09:15 A #6 SELL 70 @ 10.30
]

with open(sys.argv[1], "wb") as f:
    for m in messages:
        f.write(frame(m))
print("wrote", len(messages), "messages to", sys.argv[1])