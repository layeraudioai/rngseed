#include "../gui_dictionary.hpp"
#include <cassert>
#include <iostream>

int main() {
    using namespace dictionary_gui;
    const wchar_t single[]=L"C:\\Música\\track one.mp3\0";
    const wchar_t multi[]=L"C:\\Música\0track one.mp3\0two.wav\0";
    const wchar_t root[]=L"C:\\\0a.bin\0b.bin\0";
    const wchar_t unc[]=L"\\\\server\\share\0a.bin\0";
    auto a=unpack_selection(single,sizeof(single)/sizeof(single[0]));
    auto b=unpack_selection(multi,sizeof(multi)/sizeof(multi[0]));
    auto c=unpack_selection(root,sizeof(root)/sizeof(root[0]));
    auto d=unpack_selection(unc,sizeof(unc)/sizeof(unc[0]));
    assert(a.size()==1 && a[0]==L"C:\\Música\\track one.mp3");
    assert(b.size()==2 && b[0]==a[0] && b[1]==L"C:\\Música\\two.wav");
    assert(c.size()==2 && c[0]==L"C:\\a.bin" && c[1]==L"C:\\b.bin");
    assert(d.size()==1 && d[0]==L"\\\\server\\share\\a.bin");
    auto cmd=build_command(L"C:\\RNG Seed\\rngenc.exe",L"D:\\My Dictionary.rngdict",b);
    assert(cmd==L"\"C:\\RNG Seed\\rngenc.exe\" --make-dictionary \"D:\\My Dictionary.rngdict\" \"C:\\Música\\track one.mp3\" \"C:\\Música\\two.wav\"");
    auto smart=build_command(L"rngenc.exe",L"dict.rngdict",b,1024,false);
    assert(smart.find(L"--dict-limit-kib 1024 -- ")!=std::wstring::npos);
    auto raw=build_command(L"rngenc.exe",L"dict.rngdict",b,32,true);
    assert(raw.find(L"--dict-limit-kib 32 --dict-raw -- ")!=std::wstring::npos);
    assert(quote(L"C:\\")==L"\"C:\\\\\"");
    assert(quote(L"a\"b")==L"\"a\\\"b\"");
    bool bad=false;try{unpack_selection(single,2);}catch(const std::runtime_error&){bad=true;}assert(bad);
    bad=false;try{build_command(L"rngenc.exe",L"dict.rngdict",{std::wstring(33000,L'x')});}catch(const std::length_error&){bad=true;}assert(bad);
    bad=false;try{build_command(L"rngenc.exe",L"dict.rngdict",{});}catch(const std::runtime_error&){bad=true;}assert(bad);
    auto aio=aio_command(L"rngenc.exe",L"D:\\AIO folder",b,1024,12,8,1024,true);
    assert(aio.find(L"--aio \"D:\\AIO folder\" --dict-limit-kib 1024 --level 12 --threads 8 --memory 1024 --exhaustive -- ")!=std::wstring::npos);
    assert(aio.find(quote(b[0]))!=std::wstring::npos);
    bad=false;try{aio_command(L"rngenc.exe",L"out",b,1024,12,8,64,false);}catch(const std::invalid_argument&){bad=true;}assert(bad);
    bad=false;try{aio_command(L"rngenc.exe",L"out",{std::wstring(33000,L'x')},1024,12,8,1024,false);}catch(const std::length_error&){bad=true;}assert(bad);
    std::cout<<"PASS single, multiple, Unicode, root, UNC, command quoting and command length checks\n";
}
