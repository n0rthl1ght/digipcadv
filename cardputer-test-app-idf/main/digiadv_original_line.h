#pragma once
#include <cstdint>

namespace digiadv {
// Generated from hash-verified DigiADV app image by extract_builtin_line.py.
// Stage order comes from the original 12-byte record table at 0x3c134384.
constexpr const char* kOriginalLineNames[7] = {
  "Digi-Egg",
  "Botamon",
  "Koromon",
  "Agumon",
  "Greymon",
  "MetalGreymon",
  "WarGreymon",
};
constexpr char kOriginalLineSprites[7][1025] = {
  // 0: Digi-Egg
  {
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "..............KKKK.............."
    "............KKWWWWKK............"
    "...........KWWWWWWWWK..........."
    "..........KWWWCCWWWWWK.........."
    ".........KWWWCCCCWWWWWK........."
    ".........KWWWCCCCWWWWWK........."
    "........KWWWWWCCWWWWWWWK........"
    "........KWWWWWWWWWWPPWWK........"
    ".......KWWWWWWWWWWPPPPWWK......."
    ".......KWWWGGWWWWWPPPPWWK......."
    ".......KWWGGGGWWWWWPPWWWK......."
    ".......KWWGGGGWWWWWWWWWWK......."
    ".......KWWWGGWWWWCCWWWWWK......."
    "........KWWWWWWWCCCCWWWK........"
    "........KSSWWWWWCCCCWSSK........"
    ".........KSSSWWWWCCSSSK........."
    "..........KKSSSSSSSSKK.........."
    "............KKKKKKKK............"
  },
  // 1: Botamon
  {
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "..........KKKK..KKKK............"
    "..........KKKK..KKKK............"
    "........KKKKKKKKKKKKKK.........."
    "........KKKKKKKKKKKKKK.........."
    "......KKKKKKKKKKKKKKKKKK........"
    "......KKKKKKKKKKKKKKKKKK........"
    "......KKKKKKLLKKKKKKLLKKKK......"
    "......KKKKKKLLKKKKKKLLKKKK......"
    "......KKKKKKYYKKKKKKYYKKKK......"
    "......KKKKKKYYKKKKKKYYKKKK......"
    "......KKKKKKKKKKKKKKKKKKKK......"
    "......KKKKKKKKKKKKKKKKKKKK......"
    "........KKKKKKKKKKKKKKKK........"
    "........KKKKKKKKKKKKKKKK........"
  },
  // 2: Koromon
  {
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "................................"
    "..KKKKKKKK......KKKKKK.........."
    "..KKKKKKKK......KKKKKK.........."
    "....KKPPPPKK......KKPPKK........"
    "....KKPPPPKK......KKPPKK........"
    "......KKKKPPKK......KKPPKK......"
    "......KKKKPPKK......KKPPKK......"
    "..........KKPPKKKKKKKKKKKK......"
    "..........KKPPKKKKKKKKKKKK......"
    "..........KKPPPPPPPPPPPPKK......"
    "..........KKPPPPPPPPPPPPKK......"
    "........KKPPPPPPPPPPPPPPPPKK...."
    "........KKPPPPPPPPPPPPPPPPKK...."
    "......KKPPPPPPKKKKPPPPPPPPKK...."
    "......KKPPPPPPKKKKPPPPPPPPKK...."
    "......KKPPPPPPCCWWKKPPPPKKWWKK.."
    "......KKPPPPPPCCWWKKPPPPKKWWKK.."
    "......KKPPPPPPCCCCKKPPPPKKCCKK.."
    "......KKPPPPPPCCCCKKPPPPKKCCKK.."
    "......KKPPPPPPPPPPRRPPRRQQPPKK.."
    "......KKPPPPPPPPPPRRPPRRQQPPKK.."
    "........KKPPPPPPPPPPQQRRPPPPKK.."
    "........KKPPPPPPPPPPQQRRPPPPKK.."
    "..........KKKKKKKKKKKKKKKKKK...."
    "..........KKKKKKKKKKKKKKKKKK...."
  },
  // 3: Agumon
  {
    ".........KKKKKKKKKKKKKK........."
    ".........KKKKKKKKKKKKKK........."
    ".....KKKKLLLLLLLLKKKKKKKK......."
    ".....KKKKLLLLLLLLKKKKKKKK......."
    ".....KKYYYYYYLLYYLLLLLLLLKKKK..."
    ".....KKYYYYYYLLYYLLLLLLLLKKKK..."
    "...KKKKYYKKKKKKLLLLLLLLLLLLOOKK."
    "...KKKKYYKKKKKKLLLLLLLLLLLLOOKK."
    "...KKLLLLKKGGWWKKLLLLLLKKLLOOKK."
    "...KKLLLLKKGGWWKKLLLLLLKKLLOOKK."
    "...KKLLOOLLGGGGOOLLLLLLLLLLOOKK."
    "...KKLLOOLLGGGGOOLLLLLLLLLLOOKK."
    ".....KKLLLLLLLLLLKKOOKKKKKKKKKK."
    ".....KKLLLLLLLLLLKKOOKKKKKKKKKK."
    ".....KKOOLLOOLLLLOOKKOOLLOOKK..."
    ".....KKOOLLOOLLLLOOKKOOLLOOKK..."
    ".......KKOOLLOOOOOOOOKKKKKK....."
    ".......KKOOLLOOOOOOOOKKKKKK....."
    ".....KKLLLLLLLLLLLLLLKK........."
    ".....KKLLLLLLLLLLLLLLKK........."
    "...KKOOKKKKKKLLLLOOYYOOKKKK....."
    "...KKOOKKKKKKLLLLOOYYOOKKKK....."
    "...KKKKWWLLWWKKLLLLLLKKOOWWKK..."
    "...KKKKWWLLWWKKLLLLLLKKOOWWKK..."
    ".KKLLKKKKKKKKKKOOLLOOKKKKKKKK..."
    ".KKLLKKKKKKKKKKOOLLOOKKKKKKKK..."
    ".KKKKKKOOLLLLOOKKOOOOLLKKKK....."
    ".KKKKKKOOLLLLOOKKOOOOLLKKKK....."
    "...KKYYWWKKWWKKKKKKOOLLLLWWKK..."
    "...KKYYWWKKWWKKKKKKOOLLLLWWKK..."
    "...KKKKKKKKKKKKKK..KKKKKKKKKK..."
    "...KKKKKKKKKKKKKK..KKKKKKKKKK..."
  },
  // 4: Greymon
  {
    "..KKKK....KKKKKKKKKKKK..KK..KKKK"
    "..KKKK....KKKKKKKKKKKK..KK..KKKK"
    "..KKCCKKKKCCCCCCCCCCCCKKKKKKCCKK"
    "..KKCCKKKKCCCCCCCCCCCCKKKKKKCCKK"
    "..KKCCCCKKCCKKKKCCCCCCCCKKKKCCKK"
    "..KKCCCCKKCCKKKKCCCCCCCCKKKKCCKK"
    "....KKKKKKCCCCWWKKCCKKCCCCCCKKKK"
    "....KKKKKKCCCCWWKKCCKKCCCCCCKKKK"
    "......KKCCCCKKRRKKKKCCCCCCCCCCKK"
    "......KKCCCCKKRRKKKKCCCCCCCCCCKK"
    "........KKCCCCCCCCCCCCCCCCCCCCKK"
    "........KKCCCCCCCCCCCCCCCCCCCCKK"
    "..........KKCCCCBBBBOOBBOOOOKK.."
    "..........KKCCCCBBBBOOBBOOOOKK.."
    "KKKK......KKKKOOOOOOOOOOKKKK...."
    "KKKK......KKKKOOOOOOOOOOKKKK...."
    "KKOOKK..KKKKOOBBOOOOOOOOOOKKKK.."
    "KKOOKK..KKKKOOBBOOOOOOOOOOKKKK.."
    "KKOOBBKKOOWWKKOOBBOOOOBBKKKKWWKK"
    "KKOOBBKKOOWWKKOOBBOOOOBBKKKKWWKK"
    "..KKKKWWOOOOKKOOOOOOOOOOWWOOOOKK"
    "..KKKKWWOOOOKKOOOOOOOOOOWWOOOOKK"
    "....KKKKKKWWKKBBOOOOOOBBKKOOWWKK"
    "....KKKKKKWWKKBBOOOOOOBBKKOOWWKK"
    "....KKOOKKKKBBKKOOOOOOOOKKKKKK.."
    "....KKOOKKKKBBKKOOOOOOOOKKKKKK.."
    "......KKOOOOOOKKKKKKOOOOOOKK...."
    "......KKOOOOOOKKKKKKOOOOOOKK...."
    "....KKWWOOWWOOWWKK..KKOOOOWWKK.."
    "....KKWWOOWWOOWWKK..KKOOOOWWKK.."
    "....KKKKKKKKKKKKKK..KKKKKKKKKK.."
    "....KKKKKKKKKKKKKK..KKKKKKKKKK.."
  },
  // 5: MetalGreymon
  {
    "......KKKK..KKKKKKKKKK..KK..KKKK"
    "......KKKK..KKKKKKKKKK..KK..KKKK"
    "......KKDDKKSSSSWWSSSSKKKKKKSSKK"
    "......KKDDKKSSSSWWSSSSKKKKKKSSKK"
    "......KKBBDDSSWWSSSSSSSSSSKKDDKK"
    "......KKBBDDSSWWSSSSSSSSSSKKDDKK"
    "KKKKKKKKKKKKWWKKWWKKSSSSSSSSDDKK"
    "KKKKKKKKKKKKWWKKWWKKSSSSSSSSDDKK"
    "KKDDVVKKRRRRSSKKAABBKKSSSSSSKKKK"
    "KKDDVVKKRRRRSSKKAABBKKSSSSSSKKKK"
    "..KKDDVVKKKKSSSSSSBBBBBBSSSSSSKK"
    "..KKDDVVKKKKSSSSSSBBBBBBSSSSSSKK"
    "KKVVKKKKOOOOKKKKSSKKOOOOOOKKKK.."
    "KKVVKKKKOOOOKKKKSSKKOOOOOOKKKK.."
    "KKKKVVDDKKKKOOKKKKOOKKKKKKKKKK.."
    "KKKKVVDDKKKKOOKKKKOOKKKKKKKKKK.."
    "KKOOKKKKWWOOKKKKSSSSWWSSKKSSKK.."
    "KKOOKKKKWWOOKKKKSSSSWWSSKKSSKK.."
    "KKOOSSKKKKOOWWKKKKKKKKKKKKKK...."
    "KKOOSSKKKKOOWWKKKKKKKKKKKKKK...."
    "..KKOOKKWWOOKKOOKKSSSSKKOOKKKK.."
    "..KKOOKKWWOOKKOOKKSSSSKKOOKKKK.."
    "....KKOOKKKKOOOOOOKKKKOOVVKKSSKK"
    "....KKOOKKKKOOOOOOKKKKOOVVKKSSKK"
    "......KKOOOOKKOOOOKKOOOOOOKKKKKK"
    "......KKOOOOKKOOOOKKOOOOOOKKKKKK"
    "....KKOOOOOOKKKKKKKKOOOOKKKK...."
    "....KKOOOOOOKKKKKKKKOOOOKKKK...."
    "..KKWWOOWWOOSSKK..KKOOOOKKWWKK.."
    "..KKWWOOWWOOSSKK..KKOOOOKKWWKK.."
    "..KKKKKKKKKKKKKK..KKKKKKKKKKKK.."
    "..KKKKKKKKKKKKKK..KKKKKKKKKKKK.."
  },
  // 6: WarGreymon
  {
    "....KKKK..KKKKKKKKKK..KK..KKKK.."
    "....KKKK..KKKKKKKKKK..KK..KKKK.."
    "....KKSSKKSSSSSSSSSSKKKKKKSSKK.."
    "....KKSSKKSSSSSSSSSSKKKKKKSSKK.."
    "....KKDDSSSSKKKKWWWWSSSSKKSSKK.."
    "....KKDDSSSSKKKKWWWWSSSSKKSSKK.."
    "..KKKKKKKKSSKKWWKKWWSSWWSSSSKK.."
    "..KKKKKKKKSSKKWWKKWWSSWWSSSSKK.."
    "..KKRRKKDDSSKKGGGGKKWWSSWWKKKK.."
    "..KKRRKKDDSSKKGGGGKKWWSSWWKKKK.."
    "KKKKKKLLKKSSWWSSSSSSSSSSBBWWKK.."
    "KKKKKKLLKKSSWWSSSSSSSSSSBBWWKK.."
    "KKLLYYKKRRKKKKSSKKDDCCCCKKVVKK.."
    "KKLLYYKKRRKKKKSSKKDDCCCCKKVVKK.."
    "KKYYKKKKKKKKWWKKRRKKKKKKKKKKKK.."
    "KKYYKKKKKKKKWWKKRRKKKKKKKKKKKK.."
    "KKKKLLLLKKKKSSWWSSCCWWSSKKWWKK.."
    "KKKKLLLLKKKKSSWWSSCCWWSSKKWWKK.."
    "KKLLLLLLDDDDKKSSRRRRRRKKYYLLDDKK"
    "KKLLLLLLDDDDKKSSRRRRRRKKYYLLDDKK"
    "KKYYLLYYKKKKKKKKKKKKKKCCKKYYKKKK"
    "KKYYLLYYKKKKKKKKKKKKKKCCKKYYKKKK"
    "KKKKYYYYDDDDKKSSRRKKDDKKSSKKDDKK"
    "KKKKYYYYDDDDKKSSRRKKDDKKSSKKDDKK"
    "KKDDKKKKKKKKKKKKSSKKKKSSRRKKKK.."
    "KKDDKKKKKKKKKKKKSSKKKKSSRRKKKK.."
    "..KKKKKKCCKKKKSSKKKKKKKKCCKK...."
    "..KKKKKKCCKKKKSSKKKKKKKKCCKK...."
    "..KKWWOOWWOOWWKK..KKOOOOKKWWKK.."
    "..KKWWOOWWOOWWKK..KKOOOOKKWWKK.."
    "..KKKKKKKKKKKKKK..KKKKKKKKKKKK.."
    "..KKKKKKKKKKKKKK..KKKKKKKKKKKK.."
  },
};

// Original ASCII-pixel to RGB565 mapping at IROM 0x42007744.
constexpr std::uint16_t original_line_color(char pixel) {
  switch (pixel) {
    case 'A': return 0x6edd;
    case 'B': return 0x3313;
    case 'C': return 0x4945;
    case 'D': return 0x31a8;
    case 'G': return 0x55f0;
    case 'K': return 0x10a3;
    case 'L': return 0xff74;
    case 'O': return 0xdc25;
    case 'P': return 0xf579;
    case 'Q': return 0xc394;
    case 'R': return 0xc20b;
    case 'S': return 0xa5b8;
    case 'V': return 0x7212;
    case 'W': return 0xf7bd;
    case 'Y': return 0xf628;
    default: return 0; // '.' is transparent
  }
}
} // namespace digiadv
