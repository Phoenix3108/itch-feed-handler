#include <iostream>
#include <fstream>
#include <vector>
#include <string>
#include <unordered_set>

// Reads `size` bytes starting at msg[offset] as one big-endian number.
unsigned long long readBE(const std::vector<char>& msg, int offset, int size)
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

AddOrder decodeAdd(const std::vector<char>& msg)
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

AddOrderMPID decodeAddMPID(const std::vector<char>& msg)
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

DeleteOrder decodeDelete(const std::vector<char>& msg)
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

ExecuteOrder decodeExecute(const std::vector<char>& msg)
{
    ExecuteOrder e;
    e.timestamp = readBE(msg, 5, 6);
    e.orderRef = readBE(msg, 11, 8);
    e.executedShares = (long long)readBE(msg, 19, 4);
    e.matchNumber = readBE(msg, 23, 8);
    return e;
}

// 'X' = Order Cancel (partial), 23 bytes
struct CancelOrder {
    unsigned long long timestamp;
    unsigned long long orderRef;
    long long cancelledShares;
};

CancelOrder decodeCancel(const std::vector<char>& msg)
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

ReplaceOrder decodeReplace(const std::vector<char>& msg)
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
    char authenticity;
};

StockDir decodeStockDir(const std::vector<char>& msg)
{
    StockDir r;
    r.locate = readBE(msg, 1, 2);
    r.stock = "";
    for(int i = 11; i < 19; ++i)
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


// If id was never added, count it and print the first few.
void checkKnown(const std::unordered_set<unsigned long long>& seen,
                unsigned long long id, char type, long long& unknownRefs)
{
    if (seen.find(id) == seen.end())
    {
        unknownRefs++;
        if (unknownRefs <= 5)
        {
            std::cout << "UNKNOWN id=" << id << " in a " << type << " message\n";
        }
    }
}

int main(int argc, char* argv[])
{
    if (argc < 2) {
        std::cout << "usage: ./decode <file>\n";
        return 1;
    }
    std::ifstream in(argv[1], std::ios::binary);   // argv[1] = file path from the command line
    if (!in) {
        std::cout << "cannot open file\n";
        return 1;
    }

    std::vector<long long> counts(256, 0);

    long long addCount = 0;
    long long fCount = 0;
    long long execCount = 0;
    long long cancelCount = 0;
    long long deleteCount = 0;
    long long replaceCount = 0;

    std::unordered_set<unsigned long long> seen;   // every order ID that was added
    long long unknownRefs = 0;

    std::vector<std::string> stockName(65536,"");
    int teststocks = 0;

    unsigned long long lastTs = 0;

    int targetLocate = -1;          // -1 = not found yet
    long long targetCount = 0;

    std::vector<long long> perStock(65536, 0);   // order messages per locate

    std::vector<char> msg(65536);//using msg vector outside so that we don't have to allocate and de-allocate memory for every message 

    while (true)
    {
        // 1. read the 2-byte length
        char lenBuf[2];
        in.read(lenBuf, 2);
        if (in.gcount() < 2) {
            break;   // end of file
        }
        unsigned char b0 = static_cast<unsigned char>(lenBuf[0]);
        unsigned char b1 = static_cast<unsigned char>(lenBuf[1]);
        int length = b0 * 256 + b1;   // big-endian
        if (length == 0) {
            break;   // never happens in real ITCH; protects msg[0] below
        }

        // 2. read the message itself
        in.read(msg.data(), length);
        if (in.gcount() < length) {
            break;   // last message is chopped (file was cut mid-message)
        }

        // 3. count it by type (first byte of the message)
        unsigned char type = static_cast<unsigned char>(msg[0]);
        counts[type]++;
        lastTs = readBE(msg, 5, 6);
        int locate = readBE(msg, 1, 2);
        char t = msg[0];
        if (t == 'A' || t == 'F' || t == 'E' || t == 'X' || t == 'D' || t == 'U')
        {
            perStock[locate]++;
        }

        // 4. decode the order messages: remember added IDs, check the others
        if (msg[0] == 'A')
        {
            addCount++;
            AddOrder a = decodeAdd(msg);
            seen.insert(a.orderRef);
            if (addCount <= 5)
            {
                std::cout << "ADD id=" << a.orderRef
                          << " " << a.side
                          << " " << a.shares
                          << " " << a.stock
                          << " @ " << a.price / 10000.0 << "\n";
            }
            if (locate == targetLocate)
            {
                targetCount++;
                if (targetCount <= 30)
                {
                    std::cout << "[ARGX] ADD id=" << a.orderRef << " " << a.side << " "
                            << a.shares << " @ " << a.price / 10000.0 << "\n";
                }
            }
        }
        else if (msg[0] == 'F')
        {
            fCount++;
            AddOrderMPID f = decodeAddMPID(msg);
            seen.insert(f.a.orderRef);
            if (fCount <= 3)
            {
                std::cout << "ADD-F id=" << f.a.orderRef
                          << " " << f.a.side
                          << " " << f.a.shares
                          << " " << f.a.stock
                          << " @ " << f.a.price / 10000.0
                          << " firm=" << f.MPID << "\n";
            }
            if (locate == targetLocate)
            {
                targetCount++;
                if (targetCount <= 30)
                {
                    std::cout << "[ARGX] ADD-F id=" << f.a.orderRef
                          << " " << f.a.side
                          << " " << f.a.shares
                          << " " << f.a.stock
                          << " @ " << f.a.price / 10000.0
                          << " firm=" << f.MPID << "\n";
                }
            }
        }
        else if (msg[0] == 'E')
        {
            execCount++;
            ExecuteOrder e = decodeExecute(msg);
            checkKnown(seen, e.orderRef, 'E', unknownRefs);
            if (execCount <= 3)
            {
                std::cout << "EXEC id=" << e.orderRef
                          << " shares=" << e.executedShares
                          << " match=" << e.matchNumber << "\n";
            }
            if (locate == targetLocate)
            {
                targetCount++;
                if (targetCount <= 30)
                {
                    std::cout << "[ARGX] EXEC id=" << e.orderRef
                          << " shares=" << e.executedShares
                          << " match=" << e.matchNumber << "\n";
                }
            }
        }
        else if (msg[0] == 'X')
        {
            cancelCount++;
            CancelOrder c = decodeCancel(msg);
            checkKnown(seen, c.orderRef, 'X', unknownRefs);
            if (cancelCount <= 3)
            {
                std::cout << "CANCEL id=" << c.orderRef
                          << " shares=" << c.cancelledShares << "\n";
            }
            if (locate == targetLocate)
            {
                targetCount++;
                if (targetCount <= 30)
                {
                    std::cout << "[ARGX] CANCEL id=" << c.orderRef
                          << " shares=" << c.cancelledShares << "\n";
                }
            }
        }
        else if (msg[0] == 'D')
        {
            deleteCount++;
            DeleteOrder d = decodeDelete(msg);
            checkKnown(seen, d.orderRef, 'D', unknownRefs);
            if (deleteCount <= 3)
            {
                std::cout << "DELETE id=" << d.orderRef << "\n";
            }
            if (locate == targetLocate)
            {
                targetCount++;
                if (targetCount <= 30)
                {
                    std::cout << "[ARGX] DELETE id=" << d.orderRef << "\n";
                }
            }
        }
        else if (msg[0] == 'U')
        {
            replaceCount++;
            ReplaceOrder r = decodeReplace(msg);
            checkKnown(seen, r.oldOrderRef, 'U', unknownRefs);   // uses the old ID
            seen.insert(r.newOrderRef);                           // creates a new ID
            if (replaceCount <= 3)
            {
                std::cout << "REPLACE old=" << r.oldOrderRef
                          << " new=" << r.newOrderRef
                          << " shares=" << r.shares
                          << " @ " << r.price / 10000.0 << "\n";
            }
            if (locate == targetLocate)
            {
                targetCount++;
                if (targetCount <= 30)
                {
                    std::cout << "[ARGX] REPLACE old=" << r.oldOrderRef
                          << " new=" << r.newOrderRef
                          << " shares=" << r.shares
                          << " @ " << r.price / 10000.0 << "\n";
                }
            }
        }
        else if (msg[0] == 'R')
        {
            StockDir r = decodeStockDir(msg);
            stockName[r.locate] = r.stock;
            if (r.stock == "ARGX") targetLocate = r.locate;
            if(r.authenticity == 'T')
                teststocks++;
        }
        else if (msg[0] == 'S')
        {
            unsigned long long ts = readBE(msg, 5, 6);   // nanoseconds since midnight
            unsigned long long secs = ts / 1000000000;   // whole seconds
            int h = secs / 3600;
            int m = (secs % 3600) / 60;
            int s = secs % 60;
            std::cout << h << ":" << m << ":" << s << "\n";
            std::cout << "Message code: " << msg[11] << "\n";
        }
    }

    long long totmsgs = 0;
    for (int i = 0; i <= 255; i++)
    {
        if (counts[i] > 0)
        {
            totmsgs += counts[i];
            std::cout << static_cast<char>(i) << ": " << counts[i] << "\n";
        }
    }
    std::cout << "Total messages: " << totmsgs << "\n";
    std::cout << "Orders added (A + F + U new): " << seen.size() << "\n";
    std::cout << "Unknown references: " << unknownRefs << "\n";
    std::cout << "Stock[1] = " << stockName[1] << "\n";
    std::cout << "Stock[2] = " << stockName[2] << "\n";
    std::cout << "Test stocks = " << teststocks << "\n";

    unsigned long long secs = lastTs / 1000000000;   // whole seconds
    int h = secs / 3600;
    int m = (secs % 3600) / 60;
    int s = secs % 60;
    std::cout << "Slice ends at " << h << ":" << m << ":" << s << "\n";

    std::cout << "ARGX messages:" << targetCount << "\n";
    std::vector<long long> left = perStock;   // a copy we can change
    for (int k = 0; k < 10; k++)
    {
        int best = 0;
        for (int i = 1; i < 65536; i++)
        {
            if (left[i] > left[best]) best = i;
        }
        if (left[best] <= 0) break;   // fewer than 10 stocks had order messages
        std::cout << k + 1 << ". " << stockName[best] << " (locate " << best << "): "
                << left[best] << " order messages\n";
        left[best] = -1;
    }
    return 0;
}