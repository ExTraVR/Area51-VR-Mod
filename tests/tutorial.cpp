#include "../src/tutorial_text.hpp"
#include <cassert>
#include <cstdio>
#include <cwchar>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

static uint32_t Word(const std::vector<unsigned char>& bytes,size_t at)
{
    assert(at+4<=bytes.size());
    uint32_t v;
    std::memcpy(&v,bytes.data()+at,4);
    return v;
}

static std::wstring Wide(const std::vector<unsigned char>& bytes,size_t at)
{
    std::wstring out;
    for (;at+1<bytes.size();at+=2) {
        const wchar_t c=static_cast<wchar_t>(bytes[at]|(bytes[at+1]<<8));
        if (!c) return out;
        out+=c;
    }
    assert(false);
    return {};
}

int main()
{
    using namespace vr::tutorial;
    std::ifstream dfs("../Area 51 Game/AREA-51/STRINGS.DFS",std::ios::binary);
    std::ifstream data("../Area 51 Game/AREA-51/STRINGS.000",std::ios::binary);
    const std::vector<unsigned char> directory((std::istreambuf_iterator<char>(dfs)),{});
    assert(data && directory.size()>48);
    unsigned count=0,hangar=0;
    for (unsigned i=0;i<Word(directory,20);++i) {
        const auto p=Word(directory,36)+24*i;
        const size_t nameAt=Word(directory,44)+Word(directory,p);
        const size_t suffixAt=Word(directory,44)+Word(directory,p+4);
        assert(nameAt<directory.size() && suffixAt<directory.size());
        std::string name(reinterpret_cast<const char*>(directory.data()+nameAt));
        name+=reinterpret_cast<const char*>(directory.data()+suffixAt);
        const bool training = name=="ENG_01_BLUE_DATAPAD" || name=="ENG_02_BLACK_DATAPAD";
        if (!training && name!="ENG_04_ALIENBASE_DATAPAD" && name!="ENG_ALAMO" && name!="ENG_MSG_STRINGS") continue;
        std::vector<unsigned char> table(Word(directory,p+20));
        data.seekg(Word(directory,p+16));
        assert(data.read(reinterpret_cast<char*>(table.data()),table.size()));
        const auto entries=Word(table,0);
        const size_t base=4+4*entries;
        for (unsigned j=0;j<entries;++j) {
            auto at=base+Word(table,4+4*j);
            const auto id=Wide(table,at);
            const auto original=Wide(table,at+2*(id.size()+1));
            std::string key;
            for (const auto c:id) key+=static_cast<char>(c);
            const auto replacement=Lookup(name.c_str(),key.c_str(),true,true,true,true);
            if(training && original.find(L'\xAB')!=std::wstring::npos) assert(replacement);
            if(replacement) {
                // Empty only for the hints removed on purpose (SEARCH terminal,
                // red key card, the no-weapon ammo message).
                const bool blank = key=="BLUE_TERMINAL" || key=="BLUE_DIS_RED_KEYCARD" ||
                                   key=="BLUE_DIS_YELLOW_KEYCARD" || key=="BLUE_DIS_SEC_PASS" ||
                                   key=="BLUE_DIS_CRANE_CONTROLS" || key=="BLUE_DIS_HANG_DOOR_CONTROLS" ||
                                   key=="DOOR_ACCESS" || key=="UFO" || key=="UFO_INACT" || key=="WEAPON_ACT" ||
                                   key=="WEAPON_INACT" || key=="WEAPON_FIRE" ||
                                   key.rfind("NO_ITEM_AMMO_FAIL",0)==0;
                if (blank && name=="ENG_02_BLACK_DATAPAD") ++hangar;
                assert((std::wcslen(replacement)>0)!=blank && std::wstring(replacement).find(L'\xAB')==std::wstring::npos);
                if (!blank) ++count;
            }
        }
    }
    assert(count>=35);
    assert(hangar==6); // every first UFO hangar caption exists in the game and is blank
    assert(!Lookup("ENG_02_BLACK_DATAPAD","LIFT",true,true,true,true));   // shared with other levels
    assert(!Lookup("ENG_02_BLACK_DATAPAD","TOPHAT",true,true,true,true));
    assert(!Lookup("ENG_UI_STRINGS","BLUE_JUMP",true,true,true,true));
    assert(!Lookup("ENG_01_BLUE_DATAPAD","BLUE_OBJ_SECURE",true,true,true,true));
    const auto normal=Lookup("eng_01_blue_datapad","blue_scanner_howto",true,true,true,true);
    const auto legacy=Lookup("ENG_01_BLUE_DATAPAD","BLUE_SCANNER_HOWTO",false,true,true,true);
    assert(normal && legacy && std::wstring(normal)!=legacy);
    const auto reload=Lookup("ENG_01_BLUE_DATAPAD","BLUE_RELOAD",true,true,true,true);
    assert(reload && std::wstring(reload).find(L"rack")!=std::wstring::npos);
    assert(std::wstring(Lookup("ENG_01_BLUE_DATAPAD","BLUE_RELOAD",true,true,false,true)).find(L"rack")==std::wstring::npos);
    const auto contagion=Lookup("ENG_02_BLACK_DATAPAD","MUTANT4",true,true,true,true);
    assert(contagion && std::wstring(contagion).find(L"pull the left trigger to launch Contagion")!=std::wstring::npos);
    std::printf("PASS: %u verified campaign tutorial substitutions, original button prompts covered, option variants and unrelated strings preserved.\n",count);
}
