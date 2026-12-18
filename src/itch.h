// itch.h - Nasdaq TotalView-ITCH 5.0 message decoders.
// Offsets count from the type byte (msg[0]); the 2 length bytes are already read.
#pragma once
#include <vector>
#include <string>

// Reads `size` bytes starting at msg[offset] as one big-endian number.
inline unsigned long long readBE(const std::vector<char>& msg, int offset, int size)
{
    unsigned long long value = 0;
    for (int i = 0; i < size; i++)
    {
        unsigned char b = static_cast<unsigned char>(msg[offset + i]);
        value *= 256;
        value += b;
    }
    return value;
}

// 'A' = Add Order (anonymous), 36 bytes
struct AddOrder {
    unsigned long long timestamp;   // 6 bytes: too big for int
    unsigned long long orderRef;    // 8 bytes: the order's ID
    char side;                      // 'B' or 'S'
    long long shares;               // 4 bytes
    std::string stock;              // 8 letters, e.g. "AAPL    " -> "AAPL"
    long long price;                // 4 bytes, 4 implied decimals: 1502500 = $150.2500
};

inline AddOrder decodeAdd(const std::vector<char>& msg)
{
    AddOrder a;
    a.timestamp = readBE(msg, 5, 6);
    a.orderRef = readBE(msg, 11, 8);
    a.side = msg[19];
    a.shares = (long long)readBE(msg, 20, 4);
    a.price = (long long)readBE(msg, 32, 4);
    a.stock = "";
    for (int i = 24; i < 32; i++)
    {
        if (msg[i] == ' ')
        {
            break;
        }
        a.stock += msg[i];
    }
    return a;
}

// 'F' = Add Order with MPID Attribution: same as 'A' + 4-letter firm code at offset 36, 40 bytes
struct AddOrderMPID {
    AddOrder a;
    std::string MPID;
};

inline AddOrderMPID decodeAddMPID(const std::vector<char>& msg)
{
    AddOrderMPID f;
    f.a = decodeAdd(msg);
    f.MPID = "";
    for (int i = 36; i < 40; ++i)
    {
        f.MPID += msg[i];
    }
    return f;
}

// 'D' = Order Delete, 19 bytes
struct DeleteOrder {
    unsigned long long timestamp;
    unsigned long long orderRef;
};

inline DeleteOrder decodeDelete(const std::vector<char>& msg)
{
    DeleteOrder d;
    d.timestamp = readBE(msg, 5, 6);
    d.orderRef = readBE(msg, 11, 8);
    return d;
}

// 'E' = Order Executed, 31 bytes
struct ExecuteOrder {
    unsigned long long timestamp;
    unsigned long long orderRef;
    long long executedShares;
    unsigned long long matchNumber;   // 8-byte number: the trade's ID
};

inline ExecuteOrder decodeExecute(const std::vector<char>& msg)
{
    ExecuteOrder e;
    e.timestamp = readBE(msg, 5, 6);
    e.orderRef = readBE(msg, 11, 8);
    e.executedShares = (long long)readBE(msg, 19, 4);
    e.matchNumber = readBE(msg, 23, 8);
    return e;
}

// 'C' = Order Executed With Price, 36 bytes: same first fields as 'E',
// then printable flag (offset 31) and the price it actually traded at (offset 32).
struct ExecuteWithPrice {
    ExecuteOrder e;
    char printable;                   // 'Y' or 'N'
    long long executionPrice;         // 4 bytes, 4 implied decimals
};

inline ExecuteWithPrice decodeExecuteWithPrice(const std::vector<char>& msg)
{
    ExecuteWithPrice c;
    c.e = decodeExecute(msg);
    c.printable = msg[31];
    c.executionPrice = (long long)readBE(msg, 32, 4);
    return c;
}

// 'X' = Order Cancel (partial), 23 bytes
struct CancelOrder {
    unsigned long long timestamp;
    unsigned long long orderRef;
    long long cancelledShares;
};

inline CancelOrder decodeCancel(const std::vector<char>& msg)
{
    CancelOrder c;
    c.timestamp = readBE(msg, 5, 6);
    c.orderRef = readBE(msg, 11, 8);
    c.cancelledShares = (long long)readBE(msg, 19, 4);
    return c;
}

// 'U' = Order Replace, 35 bytes
struct ReplaceOrder {
    unsigned long long timestamp;
    unsigned long long oldOrderRef;
    unsigned long long newOrderRef;
    long long shares;
    long long price;
};

inline ReplaceOrder decodeReplace(const std::vector<char>& msg)
{
    ReplaceOrder r;
    r.timestamp = readBE(msg, 5, 6);
    r.oldOrderRef = readBE(msg, 11, 8);
    r.newOrderRef = readBE(msg, 19, 8);
    r.shares = (long long)readBE(msg, 27, 4);
    r.price = (long long)readBE(msg, 31, 4);
    return r;
}

// 'R' = Stock Directory, 39 bytes
struct StockDir {
    int locate;
    std::string stock;
    long long roundLot;
    char authenticity;                // 'P' = production (real), 'T' = test
};

inline StockDir decodeStockDir(const std::vector<char>& msg)
{
    StockDir r;
    r.locate = readBE(msg, 1, 2);
    r.stock = "";
    for (int i = 11; i < 19; ++i)
    {
        if (msg[i] == ' ')
        {
            break;
        }
        r.stock += msg[i];
    }
    r.roundLot = readBE(msg, 21, 4);
    r.authenticity = msg[29];
    return r;
}