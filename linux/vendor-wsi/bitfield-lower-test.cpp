// c++ -std=c++17 -o lower bitfield-lower-test.cpp && ./lower IN.spv OUT.spv   (exit 1: nothing to rewrite)
#include "bitfield-lower.inc"
#include <cstdio>
int main(int argc, char **argv)
{
   if (argc < 3) return 2;
   std::vector<uint32_t> in(1 << 20), out;
   FILE *f = fopen(argv[1], "rb");
   if (!f) return 2;
   in.resize(fread(in.data(), 4, in.size(), f));
   if (!lower_bitfield_insert(in.data(), in.size(), out)) return 1;
   f = fopen(argv[2], "wb");
   return f && fwrite(out.data(), 4, out.size(), f) == out.size() && !fclose(f) ? 0 : 2;
}
