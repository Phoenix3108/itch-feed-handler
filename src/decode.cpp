#include <iostream>
#include <fstream>
#include <vector>
#include <string>

// Reads `size` bytes starting at msg[offset] as one big-endian number.
unsigned long long readBE(const std::vector<char>& msg, int offset, int size)
{
    unsigned long long value = 0;
    // your loop here: for each of the `size` bytes, value = value * 256 + that byte
    for(int i=0;i<size;i++)
    {
        unsigned char b=static_cast<unsigned char>(msg[offset+i]);
        value *= 256;
        value += b;
    }
    return value;
}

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
    a.side = (char)readBE(msg, 19, 1); // can also write as msg[19] directly;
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

struct ExecuteOrder {
    unsigned long long timestamp;
    unsigned long long orderRef;
    long long executedShares;
    unsigned long long matchNumber;
};

ExecuteOrder decodeExecute(const std::vector<char> &msg)
{
    ExecuteOrder e;
    e.timestamp = readBE(msg, 5, 6);
    e.orderRef = readBE(msg, 11, 8);
    e. executedShares = (long long)readBE(msg, 19, 4);
    e.matchNumber = readBE(msg, 23, 8);
    return e;
}

struct CancelOrder {
    unsigned long long timestamp;
    unsigned long long orderRef;
    long long cancelledShares;
};

CancelOrder decodeCancel(const std::vector<char> &msg)
{
    CancelOrder c;
    c.timestamp = readBE(msg, 5, 6);
    c.orderRef = readBE(msg, 11, 8);
    c.cancelledShares = (long long)readBE(msg, 19, 4);
    return c;
}   

struct ReplaceOrder {
    unsigned long long timestamp;
    unsigned long long oldOrderRef;
    unsigned long long newOrderRef;
    long long shares;
    long long price;
};

ReplaceOrder decodeReplace(const std::vector<char> &msg)
{
    ReplaceOrder r;
    r.timestamp = readBE(msg, 5, 6);
    r.oldOrderRef = readBE(msg, 11, 8);
    r.newOrderRef = readBE(msg, 19, 8);
    r.shares = (long long)readBE(msg, 27, 4);
    r.price = (long long)readBE(msg, 31, 4);
    return r;
}

int main(int argc, char* argv[])
{
    if (argc < 2) {
        std::cout << "usage: ./count_types <file>\n";
        return 1;
    }
    std::ifstream in(argv[1], std::ios::binary);   // argv[1] = file path from the command line
    if (!in) {
        std::cout << "cannot open file\n";
        return 1;
    }

    std::vector<long long> counts(256, 0);

    long long msgNumber = 0;
    long long addCount = 0;
    long long execCount = 0;
    long long cancelCount = 0;
    long long deleteCount = 0;
    long long replaceCount = 0;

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
        std::vector<char> msg(length);
        in.read(msg.data(), length);
        if (in.gcount() < length) {
            break;   // last message is chopped (file was cut mid-message)
        }

        // 3. count it by type (first byte of the message)
        unsigned char type = static_cast<unsigned char>(msg[0]);
        counts[type]++;

        msgNumber++;

        // test readBE on the first 3 messages only
        if (msg[0] == 'A')
        {
            addCount++;
            if (addCount <= 5)
            {
                AddOrder a = decodeAdd(msg);
                std::cout << "ADD id=" << a.orderRef
                        << " " << a.side
                        << " " << a.shares
                        << " " << a.stock
                        << " @ " << a.price / 10000.0 << "\n";
            }
        }
        else if (msg[0] == 'E')
        {
            execCount++;
            if (execCount <= 3)
            {
                ExecuteOrder e = decodeExecute(msg);
                std::cout << "EXEC id=" << e.orderRef
                          << " shares=" << e.executedShares
                          << " match=" << e.matchNumber << "\n";
            }
        }
        else if (msg[0] == 'X')
        {
            cancelCount++;
            if (cancelCount <= 3)
            {
                CancelOrder c = decodeCancel(msg);
                std::cout << "CANCEL id=" << c.orderRef
                          << " shares=" << c.cancelledShares << "\n";
            }
        }
        else if (msg[0] == 'D')
        {
            deleteCount++;
            if (deleteCount <= 3)
            {
                DeleteOrder d = decodeDelete(msg);
                std::cout << "DELETE id=" << d.orderRef << "\n";
            }
        }
        else if (msg[0] == 'U')
        {
            replaceCount++;
            if (replaceCount <= 3)
            {
                ReplaceOrder r = decodeReplace(msg);
                std::cout << "REPLACE old=" << r.oldOrderRef
                          << " new=" << r.newOrderRef
                          << " shares=" << r.shares
                          << " @ " << r.price / 10000.0 << "\n";
            }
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
    return 0;
}