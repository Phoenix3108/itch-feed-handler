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
    a.side = (char)readBE(msg, 19, 1);
    a.shares = (long long)readBE(msg, 20, 4);
    a.price = (long long)readBE(msg, 32, 4);
    a.stock = "";
    for (int i = 24; i < 32; i++)
    {
        if (msg[i] == ' ') {
            break;
        }
        a.stock += msg[i];
    }
    return a;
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