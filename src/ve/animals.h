// ViceEditor - which ped models are animals.
//
// A clip keeps only the model's hash: the low 64 bits of MurmurHash3 (x64, 128 bits)
// of the model's name in lower case. Clips recorded before 0.1.4 say nothing else about
// what kind of ped it was, so the game's 261 animal models (build 1.0.2.1) are listed
// here, each with what the editor calls it.
#pragma once
#include <algorithm>
#include <cstdint>
#include <iterator>
#include "clip.h"

namespace ve::animals {

constexpr const char *kNames[] = {
    "Alligator", "Anhinga", "Armadillo", "Barracuda", "Bass", "Bat", "Bear", "Bluegill", "Boar", "Bobcat", "Caiman",
    "Caracara", "Cardinal", "Carp", "Cat", "Catfish", "Chickadee", "Chicken", "Chimpanzee", "Chubsucker", "Cobia",
    "Cockatoo", "Cormorant", "Cow", "Coyote", "Crab", "Crane", "Crocodile", "Crow", "Damselfish", "Deer", "Dodo",
    "Dog", "Dolphin", "Dolphinfish", "Drum", "Duck", "Eagle", "Eel", "Egret", "Falcon", "Finch", "Fish", "Flamingo",
    "Fly", "Fox", "Frankenfish", "Frigatebird", "Frog", "Gallinule", "Gannet", "Gar", "Goat", "Goose", "Grouper",
    "Grunt", "Gull", "Hawk", "Heron", "Herring", "Hogfish", "Horse", "Ibis", "Iguana", "Jack", "Jay", "Jellyfish",
    "Killdeer", "Lionfish", "Loon", "Macaque", "Mackerel", "Manatee", "Mermaid", "Mockingbird", "Monitor", "Monkey",
    "Mouse", "Muskrat", "Nutria", "Opossum", "Oriole", "Osprey", "Otter", "Owl", "Panther", "Parakeet", "Parrot",
    "Parrotfish", "Peafowl", "Pelican", "Permit", "Pickerel", "Pig", "Pigeon", "Porgy", "Rabbit", "Raccoon", "Rat",
    "Ray", "Robin", "Sailfish", "Sanderling", "Sandpiper", "Shark", "Sheep", "Skunk", "Snake", "Snapper", "Snook",
    "Spadefish", "Sparrow", "Spoonbill", "Squirrel", "Stingray", "Stork", "Sunfish", "Swan", "Swordfish", "Tarpon",
    "Tern", "Tiger", "Toad", "Tortoise", "Tuna", "Turkey", "Turtle", "Vulture", "Whale", "Woodpecker",
};

struct Model { uint64_t hash; uint8_t name; }; // name: into kNames
constexpr Model kModels[] = { // by hash
    {0x006B6DFC5EEB3E19ull, 96}, {0x00A7CA802D95CF65ull, 119}, {0x00B008B15630F9F8ull, 107}, {0x03BB33360683F90Bull, 37},
    {0x04018E13211264C8ull, 101}, {0x04739EA95782A9C9ull, 92}, {0x0579851101E049D1ull, 30}, {0x06AE53F9F9416B58ull, 84},
    {0x0972600D7E9EA1ECull, 67}, {0x09DF2A8FEA549FC7ull, 75}, {0x0A7F85B3E3323FAEull, 129}, {0x0A96439A006436D6ull, 6},
    {0x0B135E2D42816BCBull, 42}, {0x0C667DA1D98DF38Full, 81}, {0x0D218D6D1BC9A48Eull, 32}, {0x0D8BB09A64DBF5F9ull, 46},
    {0x11407CE84A6C4684ull, 96}, {0x124BF883A1E481BBull, 45}, {0x134769313A7D4BB8ull, 25}, {0x13ABF047DDA07FBDull, 36},
    {0x147405EB1BD01145ull, 102}, {0x14DD6EE78894DBEDull, 20}, {0x150551C453EA7AF1ull, 108}, {0x15E27C8DD4E7B55Bull, 27},
    {0x16CE78044EED2B21ull, 0}, {0x16D9C21E0562FBFBull, 114}, {0x16F688DD327AB1AFull, 108}, {0x19C29F14560B5178ull, 53},
    {0x1B875A15A0B28457ull, 57}, {0x1BB77C8D529BAC74ull, 25}, {0x1BBCE74E70DFE583ull, 93}, {0x1C0F8062993A5CE7ull, 82},
    {0x1CFE14F55D98CE23ull, 32}, {0x1D114E22446C969Dull, 122}, {0x1EB9238F686A8FFCull, 28}, {0x1F1EF3358EC2F4BCull, 128},
    {0x1FC105F712AC5FFEull, 32}, {0x20637CADD3E166C4ull, 1}, {0x20A01E0A3DFB74DFull, 55}, {0x21C22A21438D2714ull, 32},
    {0x238089A714D7AC04ull, 48}, {0x23FB60934E938F92ull, 26}, {0x261B04D6FAF12141ull, 27}, {0x26417F50D0746FE7ull, 85},
    {0x2804EC5DF4CCB358ull, 56}, {0x28AA5A0B4023564Aull, 32}, {0x2921491F2AC19A7Bull, 57}, {0x2B36F9213FE774F5ull, 70},
    {0x2B85548FF876EBACull, 107}, {0x2BAC3FDB15AB81A9ull, 0}, {0x2DA2039A58ECB543ull, 31}, {0x2F357042A15FAD2Dull, 120},
    {0x2FF03F5EA4157F80ull, 126}, {0x2FFE1F58C74E6F91ull, 6}, {0x3043EB5B92788CE1ull, 77}, {0x31A72D634EE06CFCull, 4},
    {0x3221ACA0CDC1F58Dull, 61}, {0x32AB66A590F10B28ull, 128}, {0x3483B991545EB8C3ull, 38}, {0x368842D42E48262Full, 122},
    {0x36AFAD903A6373FBull, 56}, {0x37DCBB4393B34BD3ull, 30}, {0x3851359D5123190Cull, 17}, {0x3899C402EF91761Full, 107},
    {0x389F3B73FB0A0D87ull, 17}, {0x394D5729078711DBull, 4}, {0x397755239C9BED8Eull, 126}, {0x3B07B997653A57C7ull, 0},
    {0x3B7318464FD78059ull, 32}, {0x3C01CDE11F3550CEull, 104}, {0x3CD15BC7AE86F886ull, 32}, {0x3F6AC9CC05284F83ull, 32},
    {0x3FEAC7E484A76A55ull, 23}, {0x4014084A72F4F532ull, 104}, {0x417BD40508A721A1ull, 37}, {0x41DB242711A2662Cull, 72},
    {0x428AC324A19BFBBAull, 84}, {0x43593B465A4CAEE5ull, 68}, {0x44C11C94F8351E3Full, 99}, {0x4543FAFF6B46C0C7ull, 123},
    {0x45B215F3E2E37C29ull, 45}, {0x46BD640CDD63D62Dull, 129}, {0x46D06C3AFD2299E8ull, 30}, {0x47848F158B3BCBB2ull, 40},
    {0x4AA229ACA02A13CBull, 100}, {0x4B600D7CC43F914Bull, 95}, {0x4CEF56F74A60D46Aull, 32}, {0x4F1EA219DAA1FD01ull, 27},
    {0x4FE7CCDEF490A242ull, 32}, {0x502A0DAC6F986643ull, 17}, {0x50781DF9655BC276ull, 41}, {0x524F727E17D9E3DAull, 32},
    {0x530119CE2C8C2C7Bull, 32}, {0x5346443AEC578397ull, 89}, {0x540996C4036DDA07ull, 45}, {0x55583DCC6F7F4F4Dull, 88},
    {0x567E5686EE64E605ull, 32}, {0x5768F373FBEB1D09ull, 64}, {0x590C4FEC573771A1ull, 35}, {0x5A35DA930DAC25E3ull, 127},
    {0x5B60C3986164BFBBull, 126}, {0x5BA85D8A8C5DF8FFull, 54}, {0x5BDB951FD578A409ull, 24}, {0x60484B4C8192A3B9ull, 124},
    {0x60B6B703517AE350ull, 10}, {0x617DEE7EADF9B4E4ull, 104}, {0x6380BA3264E90DFFull, 41}, {0x63CD79FA8E9A2350ull, 8},
    {0x654A68ABE90DC342ull, 58}, {0x66AF9CE05E7DB99Cull, 39}, {0x69013EA33CA9D767ull, 99}, {0x696AD784718503C1ull, 32},
    {0x698E5BAC8D94EA77ull, 86}, {0x69B3CE595C36A94Full, 32}, {0x6BF3296CA050F086ull, 54}, {0x6C1530B04FACC889ull, 63},
    {0x6DE86F7C80E4767Bull, 63}, {0x6F4CD19325065B7Full, 66}, {0x72FA12A8666EFEF6ull, 32}, {0x7443A70527844EB4ull, 34},
    {0x7527005B005C813Eull, 30}, {0x756FFE347C563523ull, 65}, {0x757D29DD008C9A10ull, 32}, {0x75A05266990C8F4Bull, 30},
    {0x763AEC56FEF02612ull, 4}, {0x77DC3510037DCE9Bull, 6}, {0x785067786233950Aull, 113}, {0x794B7CF4C221BC3Cull, 50},
    {0x79B88D477D9BB0D3ull, 12}, {0x7A838884E2AD865Cull, 8}, {0x7B17DF6E9F694C8Full, 32}, {0x7B9AE43FD3812ABCull, 23},
    {0x7DB8AF74BA896E37ull, 15}, {0x7EB1764F767D6DB6ull, 13}, {0x7EFE132328B8A025ull, 7}, {0x7F0C451F063187D9ull, 79},
    {0x7F9C9A53448B095Eull, 3}, {0x7FAA4948BF9821A5ull, 74}, {0x80EEF5A7F4B0D9A7ull, 126}, {0x813496669306689Dull, 18},
    {0x849096680F879F41ull, 104}, {0x86D61B446B73A0F8ull, 87}, {0x86F582C846A9860Eull, 32}, {0x886820B8B82C3E9Eull, 27},
    {0x89123293AF13E8B0ull, 107}, {0x8948195E4814E12Eull, 32}, {0x8B19306E7F81E808ull, 109}, {0x8C685EA75A1C78D2ull, 80},
    {0x8CC3B15E89B87F37ull, 5}, {0x8D8BB9C60CC63D76ull, 91}, {0x8E247A08E7E47EFCull, 21}, {0x8EBF18A914C983AFull, 48},
    {0x90672F82474E460Full, 32}, {0x9358E3A84ADD3C63ull, 32}, {0x93E7B25792C942F7ull, 32}, {0x94C42965DC9945D4ull, 69},
    {0x96C46FF5B2DF4D34ull, 78}, {0x984A14C449F3CDB2ull, 111}, {0x9957513219147E9Cull, 32}, {0x9C2151090FF80B2Aull, 42},
    {0x9F0F8BC9AA7474B5ull, 14}, {0x9FAFF57301B2D64Bull, 23}, {0xA069DB761A405E2Full, 65}, {0xA09E694941B76EC4ull, 32},
    {0xA13F54B1AF590A18ull, 125}, {0xA2EEE55DE09E0892ull, 107}, {0xA4042CEBCB47589Eull, 32}, {0xA4BC403328D25299ull, 32},
    {0xA6DA38950FE0CD06ull, 38}, {0xA7CF530F0F0C474Full, 116}, {0xA81503572F836490ull, 118}, {0xA89CE0D2D897711Aull, 49},
    {0xA90728165725A86Dull, 32}, {0xA935F87073B6349Bull, 105}, {0xAB0489377890EA63ull, 33}, {0xAC1AD04D7334E54Bull, 66},
    {0xAC8542F2AC438A96ull, 32}, {0xAF03E34B3CAEFB2Aull, 98}, {0xB232025905F80B59ull, 33}, {0xB2B38E40FE17F532ull, 44},
    {0xB2C77AE94D15791Cull, 2}, {0xB583B1BEC277B731ull, 72}, {0xB63445F9AC41BF1Aull, 31}, {0xB6A3DAC55A48CBAFull, 54},
    {0xB6E532E2CA5A44DBull, 51}, {0xB6F798137791350Dull, 27}, {0xB778A297C781F9F8ull, 62}, {0xB8D81A56022438CDull, 125},
    {0xBA83FD7BCC9015C9ull, 81}, {0xBA88840521297B20ull, 90}, {0xBDD54D10ADBAC9D8ull, 23}, {0xBF0968D0E726B44Cull, 32},
    {0xBFD0011105057E26ull, 127}, {0xC141C11066A12B8Full, 110}, {0xC24CB5299FDF7046ull, 76}, {0xC4E07D71B2C0169Cull, 81},
    {0xC5B27CA43A97C6F4ull, 47}, {0xC6E7E49266B1EE9Full, 85}, {0xC70D3751ADB2F360ull, 71}, {0xC8075BDF1823F37Eull, 36},
    {0xC938B3B02E22482Cull, 94}, {0xC968E5447A26CB76ull, 32}, {0xC9B1F3598F911CB1ull, 32}, {0xC9F1FF591AA8C2E2ull, 62},
    {0xCAFD90900985BFF8ull, 52}, {0xCB7E79FB88843E3Bull, 11}, {0xCBA22053E601503Aull, 32}, {0xCBA36F16F60127ABull, 104},
    {0xCC163C23E5B4C53Aull, 0}, {0xCCE78F4460AAE5DEull, 103}, {0xCE236E48E657B076ull, 83}, {0xCF12CC90403B0EC9ull, 22},
    {0xD067B5F0EDEAFCCFull, 32}, {0xD0D9D90B4952D157ull, 32}, {0xD2EB9FFBE65A59E4ull, 59}, {0xD4895EB93B0B210Dull, 106},
    {0xD4B6BD5542F359A2ull, 17}, {0xD5A1FD9B84AE619Aull, 112}, {0xD824844D21A18524ull, 0}, {0xD955E0D015E02B62ull, 90},
    {0xD9FAD6DC1C50C60Cull, 123}, {0xDA416CD962204047ull, 107}, {0xDBBA7C3D07B76953ull, 32}, {0xDD7F9E77506B9B78ull, 128},
    {0xDD858E36C43748F1ull, 32}, {0xDF44DF5198CAF527ull, 24}, {0xE07715A62483A78Full, 38}, {0xE33C86AE4646CB4Eull, 85},
    {0xE3B9AC6FEE19E020ull, 124}, {0xE502DFE97EC6494Eull, 32}, {0xE525FB690D0F7922ull, 73}, {0xE5AC21F019D0FEABull, 48},
    {0xE69175F200B551C1ull, 14}, {0xE6BB03754CFEC831ull, 87}, {0xE7F7F58DC54686D9ull, 121}, {0xE822A22C68E824A8ull, 48},
    {0xE90F78054BF7F874ull, 25}, {0xEB46F3055CFCD3B6ull, 32}, {0xEC7925849ED0145Cull, 58}, {0xED4418E4994E2A59ull, 32},
    {0xEDAC520B2013A1B1ull, 128}, {0xEFF1C667AF06119Dull, 87}, {0xF0BB751A736358B5ull, 115}, {0xF214BEDDCCA5D317ull, 32},
    {0xF2ECFE4F3DADC788ull, 19}, {0xF32D888726E0B25Eull, 32}, {0xF3928FEB8B3A9E6Aull, 32}, {0xF4023397EF3B54C1ull, 16},
    {0xF531FC253EC0DCAAull, 56}, {0xF54FE917BD4C3602ull, 43}, {0xF57BB1C97ED148F6ull, 31}, {0xF5AFAB9D3DC3D199ull, 63},
    {0xF5D268E5D381D898ull, 107}, {0xF66D786383A564C6ull, 30}, {0xF85DA27F7CF047AEull, 36}, {0xF91F69A1FA7E3482ull, 29},
    {0xF9E6D0D00315F95Full, 60}, {0xFB70E5F41A8EB361ull, 97}, {0xFC68E808B510F820ull, 9}, {0xFF5E4870D8D101D6ull, 90},
    {0xFF86739986095A63ull, 117},
};

// What to call this model ("Dog"), or null when it isn't an animal.
inline const char *nameOf(uint64_t model) {
  const Model *m = std::lower_bound(std::begin(kModels), std::end(kModels), model,
                                    [](const Model &a, uint64_t h) { return a.hash < h; });
  return m != std::end(kModels) && m->hash == model ? kNames[m->name] : nullptr;
}
inline bool isAnimal(uint64_t model) { return nameOf(model) != nullptr; }
// The recorder asked the game; for older clips the model says.
inline bool isAnimal(const ClipEntity &e) {
  if (EntityKind(e.kind) != EntityKind::Ped) return false;
  return (e.what & kWhatKnown) ? (e.what & kWhatAnimal) != 0 : isAnimal(e.model);
}

} // namespace ve::animals
