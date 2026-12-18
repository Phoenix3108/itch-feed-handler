# make_trace.py - writes trace.bin: the 8-step hand-trace stream as real ITCH bytes.
# Usage: python3 make_trace.py ~/itch-data/trace.bin
import sys

def be(value, size):                      # big-endian bytes, like readBE in reverse
    return value.to_bytes(size, "big")

def header(msg_type, locate=5):           # type, locate, tracking, 6-byte timestamp
    return msg_type.encode() + be(locate, 2) + be(0, 2) + be(1, 6)

def frame(body):                          # 2-byte length in front of every message
    return be(len(body), 2) + body

stock = b"TEST    "
directory = (header("R") + stock + b"Q" + b" " + be(100, 4) + b"N" + b"C" + b"Z "
             + b"P" + b"N" + b" " + b"1" + b"N" + be(0, 4) + b"N")

def add(order_id, side, shares, price):  return header("A") + be(order_id, 8) + side + be(shares, 4) + stock + be(price, 4)
def execute(order_id, shares):           return header("E") + be(order_id, 8) + be(shares, 4) + be(1, 8)
def cancel(order_id, shares):            return header("X") + be(order_id, 8) + be(shares, 4)
def delete(order_id):                    return header("D") + be(order_id, 8)
def replace(old, new, shares, price):    return header("U") + be(old, 8) + be(new, 8) + be(shares, 4) + be(price, 4)

messages = [
    directory,
    add(1, b"B", 100, 100000),   # 1. A #1 BUY 100 @ 10.00
    add(2, b"B", 50, 100500),    # 2. A #2 BUY 50 @ 10.05
    add(3, b"S", 80, 101000),    # 3. A #3 SELL 80 @ 10.10
    execute(2, 30),              # 4. E #2, 30 shares
    cancel(1, 40),               # 5. X #1, 40 shares
    delete(3),                   # 6. D #3
    replace(1, 4, 60, 100200),   # 7. U #1 -> #4, 60 @ 10.02
    execute(2, 20),              # 8. E #2, 20 shares
]

with open(sys.argv[1], "wb") as f:
    for m in messages:
        f.write(frame(m))
print("wrote", len(messages), "messages to", sys.argv[1])