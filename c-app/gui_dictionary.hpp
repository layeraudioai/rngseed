#pragma once
#include <cstddef>
#include <stdexcept>
#include <string>
#include <vector>

namespace dictionary_gui {
// Windows Explorer multi-select buffer: a single full path, or a directory
// followed by individual filenames, terminated with an extra NUL.
inline std::vector<std::wstring> unpack_selection(const wchar_t* buffer, std::size_t capacity) {
    if (!buffer || !capacity || !buffer[0]) return {};
    std::size_t at=0;
    auto next=[&](){
        std::size_t start=at;
        while(at<capacity && buffer[at]) ++at;
        if(at==capacity) throw std::runtime_error("Unterminated file selection");
        std::wstring value(buffer+start,at-start);
        ++at;
        return value;
    };
    std::wstring base=next();
    if(at>=capacity) throw std::runtime_error("Incomplete file selection");
    if(!buffer[at]) return {base};
    std::vector<std::wstring> files;
    if(base.back()!=L'\\'&&base.back()!=L'/') base+=L'\\';
    while(at<capacity && buffer[at]) files.push_back(base+next());
    if(at==capacity) throw std::runtime_error("Incomplete multi-file selection");
    return files;
}

// Windows CRT quoting (including spaces, quotes, and trailing backslashes).
inline std::wstring quote(const std::wstring& s) {
    std::wstring r=L"\"";
    std::size_t sl=0;
    for(wchar_t c:s){
        if(c==L'\\'){++sl;continue;}
        r.append(sl*(c==L'"'?2:1),L'\\');sl=0;
        if(c==L'"')r+=L'\\';
        r+=c;
    }
    r.append(sl*2,L'\\');
    return r+L'"';
}

inline std::wstring build_command(const std::wstring& exe,
                                  const std::wstring& dest,
                                  const std::vector<std::wstring>& files,
                                  unsigned limitKiB=0,bool raw=false) {
    if(dest.empty()||files.empty()) throw std::runtime_error("Missing dictionary output or input files");
    std::wstring cmd=quote(exe)+L" --make-dictionary "+quote(dest);
    if(limitKiB){if(limitKiB<16||limitKiB>32768)throw std::invalid_argument("Invalid dictionary limit");cmd+=L" --dict-limit-kib "+std::to_wstring(limitKiB);}
    if(raw)cmd+=L" --dict-raw";
    if(limitKiB||raw)cmd+=L" --";
    for(const auto& file:files){
        if(file.empty()) throw std::runtime_error("Empty input file name");
        cmd+=L" "+quote(file);
        // CreateProcessW allows 32767 UTF-16 code units including the NUL.
        if(cmd.size()>32766) throw std::length_error("Too many selected paths for one build; choose fewer files");
    }
    return cmd;
}
inline std::wstring aio_command(const std::wstring& exe,const std::wstring& dest,
                                const std::vector<std::wstring>& files,unsigned kib,
                                unsigned level,unsigned threads,unsigned memory,bool exhaustive) {
    if(dest.empty()||files.empty()||kib<16||kib>32768||level>20||
       threads<1||threads>256||memory<256||memory>1048576)
        throw std::invalid_argument("Invalid AIO options");
    auto cmd=quote(exe)+L" --aio "+quote(dest)+L" --dict-limit-kib "+std::to_wstring(kib)+
        L" --level "+std::to_wstring(level)+L" --threads "+std::to_wstring(threads)+
        L" --memory "+std::to_wstring(memory);
    if(exhaustive)cmd+=L" --exhaustive";
    cmd+=L" --";
    for(const auto& file:files){
        if(file.empty())throw std::invalid_argument("Empty AIO input");
        cmd+=L" "+quote(file);
        if(cmd.size()>32766)throw std::length_error("Too many selected paths for one AIO package");
    }
    return cmd;
}
} // namespace dictionary_gui
