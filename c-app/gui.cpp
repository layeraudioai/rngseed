#include "version.hpp"
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define NOMINMAX
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <string>
#include <vector>
#include <commctrl.h>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <utility>
#include <shlobj.h>
#include <objbase.h>
#include "gui_dictionary.hpp"
#include "gui_batch.hpp"
static HWND input,output,level,codec,status,window,dictionaryBox,shortBox,patternsBox,manualPatternsBox,dictSizeBox,dictRawBox;
static HANDLE child=nullptr, pipeRead=nullptr;
static HWND console, progressLabel, threadsBox, memoryBox, exhaustiveBox, depthBox;
static HWND miniBox,rngSlider,lossSlider,rngValue,lossValue;
static WNDPROC consoleOriginal;
static std::wstring percent(int n){auto f=std::to_wstring(10000+n%10000);return std::to_wstring(n/10000)+L"."+f.substr(1);}
static LRESULT CALLBACK consoleProc(HWND h,UINT m,WPARAM w,LPARAM l){
 switch(m){case WM_LBUTTONDOWN:case WM_LBUTTONUP:case WM_LBUTTONDBLCLK:case WM_RBUTTONDOWN:case WM_RBUTTONUP:case WM_CONTEXTMENU:case WM_KEYDOWN:case WM_CHAR:case WM_SYSKEYDOWN: return 0;
 case WM_SETFOCUS:{auto r=CallWindowProcW(consoleOriginal,h,m,w,l);HideCaret(h);return r;}
 case WM_SETCURSOR:if(LOWORD(l)==HTCLIENT){SetCursor(LoadCursor(nullptr,IDC_ARROW));return TRUE;}break;}
 return CallWindowProcW(consoleOriginal,h,m,w,l);
}
static bool cancelled=false;
static std::wstring pendingDictionary, pendingAio;
static batch_gui::Queue batchQueue;
static std::wstring batchExe;
static std::vector<std::wstring> droppedFiles;
static std::filesystem::path settingsDir;
static std::ofstream operationLog;
static ULONGLONG started=0;
static HWND profileBox;
static void initSettings(){wchar_t path[MAX_PATH];if(SUCCEEDED(SHGetFolderPathW(nullptr,CSIDL_LOCAL_APPDATA,nullptr,SHGFP_TYPE_CURRENT,path))){settingsDir=std::filesystem::path(path)/L"RNGSeed";std::error_code ec;std::filesystem::create_directories(settingsDir,ec);if(ec)settingsDir.clear();}}
static void logText(const std::wstring& s){if(!operationLog)return;int n=WideCharToMultiByte(CP_UTF8,0,s.data(),int(s.size()),nullptr,0,nullptr,nullptr);if(n>0){std::string b(n,'\0');WideCharToMultiByte(CP_UTF8,0,s.data(),int(s.size()),b.data(),n,nullptr,nullptr);operationLog.write(b.data(),b.size());operationLog.flush();}}

static void append(const std::wstring& s){
 logText(s);
 if(GetWindowTextLengthW(console)>500000)SetWindowTextW(console,L"[Older console output cleared]\r\n");
 SendMessageW(console,EM_SETREADONLY,FALSE,0);const int end=GetWindowTextLengthW(console);SendMessageW(console,EM_SETSEL,end,end);SendMessageW(console,EM_REPLACESEL,FALSE,reinterpret_cast<LPARAM>(s.c_str()));SendMessageW(console,EM_SETREADONLY,TRUE,0);SendMessageW(console,EM_SCROLLCARET,0,0);
}
static std::string pending;
static void drain(bool final=false){
 DWORD avail=0,n=0;char buf[4096];unsigned budget=final?1048576:65536;
 while(pipeRead&&budget&&PeekNamedPipe(pipeRead,nullptr,0,nullptr,&avail,nullptr)&&avail){
 if(!ReadFile(pipeRead,buf,(avail<DWORD(sizeof(buf))?avail:DWORD(sizeof(buf))),&n,nullptr)||!n)break;
 pending.append(buf,n);budget-=n;
 }
 size_t end=final?pending.size():pending.find_last_of('\n');if(end==std::string::npos)return;if(!final)++end;
 std::string bytes=pending.substr(0,end);pending.erase(0,end);if(bytes.empty())return;
 int len=MultiByteToWideChar(CP_UTF8,0,bytes.data(),int(bytes.size()),nullptr,0);std::wstring wide(len,L'\0');MultiByteToWideChar(CP_UTF8,0,bytes.data(),int(bytes.size()),wide.data(),len);
 std::wstring normalized;for(wchar_t c:wide){if(c==L'\n'&&(normalized.empty()||normalized.back()!=L'\r'))normalized+=L'\r';normalized+=c;}append(normalized);
 auto pos=wide.rfind(L"Progress ");if(pos!=std::wstring::npos)SetWindowTextW(progressLabel,wide.substr(pos,wide.find(L'\n',pos)-pos).c_str());
}

static std::wstring text(HWND h){int n=GetWindowTextLengthW(h);std::wstring s(n+1,L'\0');GetWindowTextW(h,s.data(),n+1);s.resize(n);return s;}
static std::filesystem::path profilePath(int slot){return settingsDir/(L"profile-"+std::to_wstring(slot)+L".ini");}
static void saveSettings(int slot){if(settingsDir.empty())return;auto p=profilePath(slot);auto put=[&](const wchar_t* k,int v){return WritePrivateProfileStringW(L"Compression",k,std::to_wstring(v).c_str(),p.c_str())!=0;};auto sel=[](HWND h){return int(SendMessageW(h,CB_GETCURSEL,0,0));};auto number=[](HWND h,int def,int max){try{auto s=text(h);size_t n;int v=std::stoi(s,&n);return n==s.size()&&v>0&&v<=max?v:def;}catch(...){return def;}};bool ok=true;ok&=put(L"level",sel(level));ok&=put(L"codec",sel(codec));ok&=put(L"depth",sel(depthBox));ok&=put(L"minify",sel(miniBox));ok&=put(L"threads",number(threadsBox,8,256));ok&=put(L"memory",number(memoryBox,1024,1048576));ok&=put(L"exhaustive",int(SendMessageW(exhaustiveBox,BM_GETCHECK,0,0)));ok&=put(L"patterns",int(SendMessageW(patternsBox,BM_GETCHECK,0,0)));ok&=put(L"manualPatterns",int(SendMessageW(manualPatternsBox,BM_GETCHECK,0,0)));ok&=put(L"dictSize",sel(dictSizeBox));ok&=put(L"dictRaw",int(SendMessageW(dictRawBox,BM_GETCHECK,0,0)));ok&=put(L"rng",int(SendMessageW(rngSlider,TBM_GETPOS,0,0)));ok&=put(L"loss",int(SendMessageW(lossSlider,TBM_GETPOS,0,0)));if(!ok)SetWindowTextW(status,L"Could not save settings.");}
static void loadSettings(int slot){if(settingsDir.empty())return;auto p=profilePath(slot);auto get=[&](const wchar_t* k,int d,int lo,int hi){return std::clamp(int(GetPrivateProfileIntW(L"Compression",k,d,p.c_str())),lo,hi);};SendMessageW(level,CB_SETCURSEL,get(L"level",12,0,20),0);SendMessageW(codec,CB_SETCURSEL,get(L"codec",0,0,13),0);SendMessageW(depthBox,CB_SETCURSEL,get(L"depth",0,0,6),0);SendMessageW(miniBox,CB_SETCURSEL,get(L"minify",0,0,2),0);SetWindowTextW(threadsBox,std::to_wstring(get(L"threads",8,1,256)).c_str());SetWindowTextW(memoryBox,std::to_wstring(get(L"memory",1024,1,1048576)).c_str());SendMessageW(exhaustiveBox,BM_SETCHECK,get(L"exhaustive",0,0,1),0);SendMessageW(patternsBox,BM_SETCHECK,get(L"patterns",1,0,1),0);SendMessageW(manualPatternsBox,BM_SETCHECK,get(L"manualPatterns",0,0,1),0);SendMessageW(dictSizeBox,CB_SETCURSEL,get(L"dictSize",6,0,11),0);SendMessageW(dictRawBox,BM_SETCHECK,get(L"dictRaw",0,0,1),0);SendMessageW(rngSlider,TBM_SETPOS,TRUE,get(L"rng",0,0,1000));SendMessageW(lossSlider,TBM_SETPOS,TRUE,get(L"loss",0,0,100000));SendMessageW(window,WM_HSCROLL,0,0);}
using dictionary_gui::quote;
static void browse(HWND h,bool save){wchar_t buf[32768]={};OPENFILENAMEW f{};f.lStructSize=sizeof(f);f.hwndOwner=window;f.lpstrFile=buf;f.nMaxFile=32768;f.lpstrFilter=L"All files\0*.*\0\0";f.Flags=OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST|(save?OFN_OVERWRITEPROMPT:OFN_FILEMUSTEXIST);if(save?GetSaveFileNameW(&f):GetOpenFileNameW(&f))SetWindowTextW(h,buf);}
static std::wstring companion(bool encoder){
 wchar_t path[32768];DWORD n=GetModuleFileNameW(nullptr,path,32768);
 if(!n||n>=32768){SetWindowTextW(status,L"Cannot locate companion executable.");return {};}
 std::wstring exe(path,n);auto slash=exe.find_last_of(L"\\/");
 if(slash==std::wstring::npos){SetWindowTextW(status,L"Cannot locate companion executable.");return {};}
 exe.resize(slash+1);exe+=encoder?L"rngenc.exe":L"rnggen.exe";return exe;
}
static bool startProcess(const std::wstring& exe,std::wstring cmd,const std::wstring& title,
                         std::wstring dictionaryOutput={}, const std::wstring& workingDirectory={}){
 if(child)return false;
 if(cmd.size()>32766){SetWindowTextW(status,L"Command is too long; use fewer input paths.");return false;}
SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};HANDLE wr=nullptr;if(!CreatePipe(&pipeRead,&wr,&sa,0)){append(L"Cannot create console pipe.\r\n");return false;}if(!SetHandleInformation(pipeRead,HANDLE_FLAG_INHERIT,0)){CloseHandle(pipeRead);CloseHandle(wr);pipeRead=nullptr;return false;}HANDLE nul=CreateFileW(L"NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,&sa,OPEN_EXISTING,0,nullptr);if(nul==INVALID_HANDLE_VALUE){CloseHandle(pipeRead);CloseHandle(wr);pipeRead=nullptr;return false;}STARTUPINFOW si{};si.cb=sizeof(si);si.dwFlags=STARTF_USESTDHANDLES;si.hStdOutput=wr;si.hStdError=wr;si.hStdInput=nul;PROCESS_INFORMATION pi{};if(!CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW,nullptr,workingDirectory.empty()?nullptr:workingDirectory.c_str(),&si,&pi)){DWORD err=GetLastError();CloseHandle(wr);CloseHandle(nul);CloseHandle(pipeRead);pipeRead=nullptr;append(L"Launch error: "+std::to_wstring(err)+L"\r\n");SetWindowTextW(status,L"Cannot launch companion executable.");return false;}CloseHandle(wr);CloseHandle(nul);CloseHandle(pi.hThread);cancelled=false;pending.clear();pendingDictionary=std::move(dictionaryOutput);saveSettings(0);started=GetTickCount64();if(!settingsDir.empty()){operationLog.clear();operationLog.open(settingsDir/L"operations.log",std::ios::binary|std::ios::app);}SetWindowTextW(progressLabel,L"Progress: waiting");append(L"\r\n--- "+title+L" ---\r\n");child=pi.hProcess;SetWindowTextW(status,pendingDictionary.empty()?L"Running — see live console.":L"Building dictionary — see live console.");SetTimer(window,1,200,nullptr);return true;
}
// A common command builder keeps the single-file and batch settings identical.
// Calls are made before starting the queue, so queued settings are immutable.
static std::wstring makeCommand(int mode,const std::wstring& exe,const std::wstring& in,
                                std::wstring out,const std::wstring& dictionary,bool forceFile=false){
 bool shortSeed=mode==4||mode==5,encoding=mode==0||shortSeed;
 std::wstring cmd=quote(exe);
 if(encoding){
  if(out.empty())out=in+L".rngseed";
  auto c=text(codec);
  cmd+=L" "+quote(in)+L" "+text(level)+L" --codec "+(c==L"ultimate"?std::wstring(L"auto --ultimate"):c.rfind(L"native-",0)==0?std::wstring(L"auto --")+c:c);
  if(shortSeed)cmd+=L" --short "+quote(text(shortBox));
  if(mode!=4)cmd+=L" --file "+quote(out);
  if(mode==5)cmd+=L" --print-seed";
 }else{
  if(mode==2)cmd+=L" --verify";
  if(mode==3)cmd+=L" --inspect";
  std::error_code ec;bool printable=!forceFile&&in.size()>3&&in[0]==L'R'&&in[2]==L'.'&&!std::filesystem::exists(std::filesystem::path(in),ec);
  cmd+=(printable?L" ":L" --file ")+quote(in);
  if(mode==1&&!out.empty())cmd+=L" --output "+quote(out);
 }
 if(encoding){
  auto c=text(codec);
  bool manual=c!=L"auto"&&c!=L"ultimate"&&c!=L"patterns"&&c!=L"patterns-fast"&&c.rfind(L"native-",0)!=0;
  if(manual&&SendMessageW(manualPatternsBox,BM_GETCHECK,0,0)==BST_CHECKED)cmd+=L" --fast-patterns";
  if((text(codec)==L"auto"||text(codec)==L"ultimate")&&SendMessageW(patternsBox,BM_GETCHECK,0,0)!=BST_CHECKED&&dictionary.empty())cmd+=L" --no-patterns";
  if(SendMessageW(exhaustiveBox,BM_GETCHECK,0,0)==BST_CHECKED)cmd+=L" --exhaustive";
  if(text(codec)==L"ultimate"||text(codec).rfind(L"native-",0)==0)cmd+=L" --depth "+quote(text(depthBox));
  cmd+=L" --minify "+std::wstring(SendMessageW(miniBox,CB_GETCURSEL,0,0)==2?L"metadata":SendMessageW(miniBox,CB_GETCURSEL,0,0)==1?L"reversible":L"off");
  cmd+=L" --rng "+percent(int(SendMessageW(rngSlider,TBM_GETPOS,0,0)))+L" --lossy "+percent(int(SendMessageW(lossSlider,TBM_GETPOS,0,0)));
 }
 if(!dictionary.empty())cmd+=L" --dictionary "+quote(dictionary);
 cmd+=L" --progress --threads "+quote(text(threadsBox))+L" --memory "+quote(text(memoryBox));
 return cmd;
}
static bool approveEncoding(int mode){
 if(mode!=0&&mode!=4&&mode!=5)return true;
 auto c=text(codec);
 bool manual=c!=L"auto"&&c!=L"ultimate"&&c!=L"patterns"&&c!=L"patterns-fast"&&c.rfind(L"native-",0)!=0;
 bool direct=c==L"patterns"||c==L"patterns-fast"||(manual&&(!text(dictionaryBox).empty()||SendMessageW(manualPatternsBox,BM_GETCHECK,0,0)==BST_CHECKED));
 if(direct&&(SendMessageW(miniBox,CB_GETCURSEL,0,0)!=0||SendMessageW(rngSlider,TBM_GETPOS,0,0)>0||SendMessageW(lossSlider,TBM_GETPOS,0,0)>0)){
  SetWindowTextW(status,L"Pattern mode is lossless: turn off minify, shuffle and lossy settings.");return false;
 }
 if((mode==4||mode==5)&&SendMessageW(lossSlider,TBM_GETPOS,0,0)>0){SetWindowTextW(status,L"Short seeds require lossless mode.");return false;}
 if(SendMessageW(lossSlider,TBM_GETPOS,0,0)>0)
  return MessageBoxW(window,L"Lossy output may be unusable. Original inputs are preserved. Continue?",L"Lossy compression",MB_YESNO|MB_ICONWARNING)==IDYES;
 return true;
}
static void launch(int mode){
 if(child||batchQueue.active)return;
 auto in=text(input);if(in.empty()){SetWindowTextW(status,L"Select an input file.");return;}
 auto exe=companion(mode==0||mode==4);if(exe.empty()||!approveEncoding(mode))return;
 startProcess(exe,makeCommand(mode,exe,in,text(output),text(dictionaryBox)),L"New operation");
}
static bool samePath(const std::wstring& a,const std::wstring& b){
 return CompareStringOrdinal(a.c_str(),-1,b.c_str(),-1,TRUE)==CSTR_EQUAL;
}
// Shared multi-file picker. Further batches may come from other folders.
static std::vector<std::wstring> pickFiles(const wchar_t* title,const wchar_t* filter){
 std::vector<std::wstring> files;
 for(;;){
  std::vector<wchar_t> buf(32768,L'\0');
  OPENFILENAMEW pick{};pick.lStructSize=sizeof(pick);pick.hwndOwner=window;
  pick.lpstrFile=buf.data();pick.nMaxFile=static_cast<DWORD>(buf.size());
  pick.lpstrFilter=filter;pick.lpstrTitle=title;
  pick.Flags=OFN_EXPLORER|OFN_ALLOWMULTISELECT|OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
  if(!GetOpenFileNameW(&pick)){
   if(CommDlgExtendedError()){SetWindowTextW(status,L"Could not select files. Try fewer source files.");return {};}
   break;
  }
  try{
   auto selected=dictionary_gui::unpack_selection(buf.data(),buf.size());
   for(auto& file:selected)if(std::none_of(files.begin(),files.end(),[&](const auto& f){return samePath(f,file);}))files.push_back(std::move(file));
  }catch(const std::exception&){SetWindowTextW(status,L"Invalid file selection.");return {};}
  if(files.empty())return {};
  int more=MessageBoxW(window,(std::to_wstring(files.size())+L" source files selected.\n\nAdd files from another folder?").c_str(),
                       title,MB_YESNOCANCEL|MB_ICONQUESTION);
  if(more==IDCANCEL)return {};
  if(more!=IDYES)break;
 }
 return files;
}
static std::vector<std::wstring> selectFiles(const wchar_t* title,const wchar_t* filter){
 if(!droppedFiles.empty()){
  const auto msg=L"Use the "+std::to_wstring(droppedFiles.size())+L" files dropped into the window?\nYes: use these files. No: select other files.";
  int answer=MessageBoxW(window,msg.c_str(),title,MB_YESNOCANCEL|MB_ICONQUESTION);
  if(answer==IDCANCEL)return {};
  if(answer==IDYES)return droppedFiles;
  droppedFiles.clear();
 }
 return pickFiles(title,filter);
}
static void acceptDrop(HDROP d){
 if(child||batchQueue.active){DragFinish(d);return;}
 try{
  std::vector<std::wstring> selected;
  UINT count=DragQueryFileW(d,0xffffffff,nullptr,0);
  for(UINT i=0;i<count;++i){
   UINT n=DragQueryFileW(d,i,nullptr,0);
   if(!n)continue;
   std::wstring name(n+1,L'\0');
   if(DragQueryFileW(d,i,name.data(),n+1)!=n)continue;
   name.resize(n);
   std::error_code ec;
   if(!std::filesystem::is_regular_file(std::filesystem::path(name),ec)||ec)continue;
   if(std::none_of(selected.begin(),selected.end(),[&](const auto& f){return samePath(f,name);}))selected.push_back(std::move(name));
  }
  if(selected.size()==1){
   droppedFiles.clear();
   SetWindowTextW(input,selected.front().c_str());
   SetWindowTextW(status,L"File selected.");
  }else if(!selected.empty()){
   droppedFiles=std::move(selected);
   SetWindowTextW(input,L"");
   SetWindowTextW(status,(std::to_wstring(droppedFiles.size())+L" files selected. Choose AIO, a Batch action or Build many...").c_str());
  }else{
   droppedFiles.clear();
   SetWindowTextW(status,L"Drop individual files, not folders.");
  }
 }catch(const std::exception&){SetWindowTextW(status,L"Could not read dropped files.");}
 DragFinish(d);
}
static std::wstring pickFolder(const wchar_t* title){
 wchar_t display[MAX_PATH]={};
 BROWSEINFOW bi{};bi.hwndOwner=window;bi.lpszTitle=title;bi.pszDisplayName=display;
 bi.ulFlags=BIF_RETURNONLYFSDIRS|BIF_NEWDIALOGSTYLE|BIF_EDITBOX;
 // The main thread initializes COM before creating the window.
 auto item=SHBrowseForFolderW(&bi);if(!item)return {};
 wchar_t path[MAX_PATH]={};
 bool ok=SHGetPathFromIDListW(item,path)!=FALSE;
 CoTaskMemFree(item);
 if(!ok){SetWindowTextW(status,L"Could not choose a filesystem folder.");return {};}
 return path;
}
static std::wstring batchSummary(){
 return L"Batch: "+std::to_wstring(batchQueue.succeeded)+L" succeeded, "+
        std::to_wstring(batchQueue.failed)+L" failed, "+
        std::to_wstring(batchQueue.interrupted)+L" cancelled, "+
        std::to_wstring(batchQueue.remaining())+L" not started.";
}
static void finishBatch(){
 auto summary=batchSummary();
 batchQueue.end();
 SetWindowTextW(status,summary.c_str());
 SetWindowTextW(progressLabel,L"Progress: batch finished");
 append(L"\r\n"+summary+L"\r\n");
}
static void startNextBatch(){
 const auto* job=batchQueue.take();
 if(!job){finishBatch();return;}
 auto label=L"Batch "+std::to_wstring(batchQueue.next)+L"/"+std::to_wstring(batchQueue.jobs.size())+L": "+job->label;
 if(!startProcess(batchExe,job->command,label,L"",job->workingDirectory)){
  batchQueue.complete(false);
  append(L"Batch stopped: could not launch the next operation.\r\n");
  finishBatch();
  return;
 }
 SetWindowTextW(status,label.c_str());
}
static void launchBatch(int mode){
 if(child||batchQueue.active){SetWindowTextW(status,L"Wait for the current operation or cancel it first.");return;}
 bool encoding=mode==0||mode==5;
 auto exe=companion(encoding);if(exe.empty())return;
 static const wchar_t all[]=L"All files\0*.*\0\0";
 static const wchar_t seeds[]=L"RNGSeed files (*.rngseed)\0*.rngseed\0All files\0*.*\0\0";
 auto files=selectFiles(mode==5?L"Batch short seeds: select source files":mode==0?L"Batch encode: select source files":mode==1?L"Batch restore: select seeds":L"Batch verify: select seeds",encoding?all:seeds);
 if(files.empty()||!approveEncoding(mode))return;
 auto folder=mode==2?std::wstring{}:pickFolder(encoding?L"Choose a folder for the individual .rngseed outputs":L"Choose a folder to restore files into");
 if(mode!=2&&folder.empty())return;
 try{
  namespace fs=std::filesystem;
  auto dictionary=text(dictionaryBox);
  if(!dictionary.empty())dictionary=fs::absolute(fs::path(dictionary)).wstring();
  if(mode==1&&MessageBoxW(window,L"Each seed is restored using its stored original filename. Existing files are never overwritten; failures are logged and the batch continues.",L"Batch restore",MB_OKCANCEL|MB_ICONINFORMATION)!=IDOK)return;
  std::vector<std::wstring> reserved;
  std::vector<batch_gui::Job> jobs; jobs.reserve(files.size());
  for(auto& file:files){
   auto source=fs::absolute(fs::path(file));
   std::wstring dest;
   if(encoding){
    auto name=batch_gui::choose_seed_name(source.filename().wstring(),[&](const std::wstring& candidate){
     auto path=fs::path(folder)/candidate;
     if(fs::exists(path))return true;
     return std::any_of(reserved.begin(),reserved.end(),[&](const auto& used){return samePath(used,candidate);});
    });
    reserved.push_back(name);dest=(fs::path(folder)/name).wstring();
   }
   auto command=makeCommand(mode,exe,source.wstring(),dest,dictionary,true);
   if(command.size()>32766)throw std::length_error("Command line too long");
   auto label=source.wstring();
   if(encoding)label+=L" -> "+dest;
   jobs.push_back({std::move(command),std::move(label),mode==1?folder:L""});
  }
  batchExe=exe;
  batchQueue.start(std::move(jobs));
  startNextBatch();
 }catch(const std::exception&){
  SetWindowTextW(status,L"Could not prepare batch. Check paths and output folder.");
 }
}

static void launchAio(){
 if(child||batchQueue.active){SetWindowTextW(status,L"Wait for the current operation or cancel it first.");return;}
 auto files=selectFiles(L"AIO: select all source files to learn and encode",L"All files\0*.*\0\0");
 if(files.empty())return;
 auto parent=pickFolder(L"Choose the parent folder for a new AIO package");
 if(parent.empty())return;
 auto exe=companion(true);if(exe.empty())return;
 try{
  namespace fs=std::filesystem;
  fs::path dest;
  for(unsigned n=1;;++n){
   dest=fs::path(parent)/(n==1?L"RNGSeed-AIO":L"RNGSeed-AIO ("+std::to_wstring(n)+L")");
   std::error_code ec;auto st=fs::symlink_status(dest,ec);
   if(ec&&ec!=std::errc::no_such_file_or_directory)throw fs::filesystem_error("Check AIO output",dest,ec);
   if(!fs::exists(st))break;
  }
  auto number=[](HWND control){auto str=text(control);size_t pos=0;auto n=std::stoul(str,&pos);if(pos!=str.size()||n>1048576)throw std::invalid_argument("Invalid number");return static_cast<unsigned>(n);};
  bool deep=SendMessageW(exhaustiveBox,BM_GETCHECK,0,0)==BST_CHECKED;
  if(deep){
   int answer=MessageBoxW(window,L"Exhaustive is enabled and can be very slow. Use the full search?\nYes: exhaustive. No: fast AIO.",L"AIO search mode",MB_YESNOCANCEL|MB_ICONQUESTION|MB_DEFBUTTON2);
   if(answer==IDCANCEL||answer==0)return;
   deep=answer==IDYES;
  }
  auto cmd=dictionary_gui::aio_command(exe,dest.wstring(),files,number(dictSizeBox),
       static_cast<unsigned>(SendMessageW(level,CB_GETCURSEL,0,0)),number(threadsBox),number(memoryBox),deep);
  append(deep?L"AIO exhaustive: slow full codec and dictionary search.\r\n":L"AIO fast: sample-selected codecs, adaptive shared dictionary profiles, lossless verification.\r\n");
  if(startProcess(exe,std::move(cmd),L"AIO optimize "+std::to_wstring(files.size())+L" files")){
   pendingAio=dest.wstring();
   SetWindowTextW(status,L"AIO: learning and verifying — see live console.");
  }
 }catch(const std::length_error&){SetWindowTextW(status,L"Too many selected paths; choose fewer source files.");}
 catch(const std::exception&){SetWindowTextW(status,L"AIO needs valid settings (at least 256 MiB memory) and a writable parent folder.");}
}
static void buildDictionary(){
 if(child||batchQueue.active){SetWindowTextW(status,L"Wait for the current operation or cancel it first.");return;}
 auto files=selectFiles(L"Build one dictionary: select source files",L"All files\0*.*\0\0");
 if(files.empty())return;
 // Offer a new .rngdict file. The CLI does not overwrite existing files.
 wchar_t dest[32768]=L"dictionary.rngdict";
 OPENFILENAMEW save{};save.lStructSize=sizeof(save);save.hwndOwner=window;
 save.lpstrFile=dest;save.nMaxFile=32768;save.lpstrFilter=L"RNGSeed dictionaries (*.rngdict)\0*.rngdict\0All files\0*.*\0\0";
 save.lpstrDefExt=L"rngdict";save.lpstrTitle=L"Save new shared dictionary";
 save.Flags=OFN_EXPLORER|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|OFN_NOREADONLYRETURN;
 for(;;){
  if(!GetSaveFileNameW(&save)){
   if(CommDlgExtendedError())SetWindowTextW(status,L"Could not choose a dictionary output file.");
   return;
  }
  std::error_code ec;
  if(!std::filesystem::exists(dest,ec)&&!ec)break;
  MessageBoxW(window,L"Choose a new dictionary filename. Existing files are not overwritten.",
              L"Dictionary output",MB_OK|MB_ICONWARNING);
 }
 auto exe=companion(true);if(exe.empty())return;
 try{
  auto kib=static_cast<unsigned>(std::stoul(text(dictSizeBox)));
  auto cmd=dictionary_gui::build_command(exe,dest,files,kib,SendMessageW(dictRawBox,BM_GETCHECK,0,0)==BST_CHECKED);
  startProcess(exe,std::move(cmd),L"Build dictionary ("+std::to_wstring(files.size())+L" source files)",dest);
 }catch(const std::length_error&){SetWindowTextW(status,L"Too many selected paths; choose fewer source files.");}
 catch(const std::exception&){SetWindowTextW(status,L"Could not prepare dictionary build.");}
}

static void inspectDictionary(){
 if(child||batchQueue.active)return;
 auto dict=text(dictionaryBox);if(dict.empty()){SetWindowTextW(status,L"Select a dictionary to inspect.");return;}
 auto exe=companion(false);if(exe.empty())return;
 startProcess(exe,quote(exe)+L" --inspect-dictionary "+quote(dict),L"Inspect shared dictionary");
}
static HWND control(const wchar_t* cls,const wchar_t* label,int x,int y,int w,int h,int id,DWORD style=0){HWND a=CreateWindowW(cls,label,WS_CHILD|WS_VISIBLE|style,x,y,w,h,window,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);SendMessageW(a,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);return a;}
static LRESULT CALLBACK proc(HWND h,UINT m,WPARAM w,LPARAM l){switch(m){case WM_CREATE:{window=h;control(L"STATIC",L"Input file / seed",15,15,450,20,0);control(L"BUTTON",L"AIO...",485,10,85,24,34);input=control(L"EDIT",L"",15,38,460,25,0,WS_BORDER|ES_AUTOHSCROLL);control(L"BUTTON",L"Browse",485,38,85,25,1);control(L"STATIC",L"Output (optional)",15,75,450,20,0);output=control(L"EDIT",L"",15,98,460,25,0,WS_BORDER|ES_AUTOHSCROLL);control(L"BUTTON",L"Browse",485,98,85,25,2);control(L"STATIC",L"Level",15,138,55,22,0);level=control(L"COMBOBOX",L"",75,135,80,250,0,CBS_DROPDOWNLIST);for(int i=0;i<=20;++i)SendMessageW(level,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(std::to_wstring(i).c_str()));SendMessageW(level,CB_SETCURSEL,12,0);control(L"STATIC",L"Codec",180,138,60,22,0);codec=control(L"COMBOBOX",L"",240,135,150,250,0,CBS_DROPDOWNLIST);for(auto c:{L"auto",L"ultimate",L"native-lz4",L"native-zstd",L"native-xz",L"lz4",L"zstd",L"lzma2",L"raw",L"procedural",L"hybrid",L"context",L"patterns",L"patterns-fast"})SendMessageW(codec,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(c));SendMessageW(codec,CB_SETCURSEL,0,0);control(L"STATIC",L"Short seed limit",15,161,110,20,0);shortBox=control(L"EDIT",L"128",130,158,65,24,0,WS_BORDER|ES_NUMBER);control(L"BUTTON",L"Print short seed",205,158,145,24,14);patternsBox=control(L"BUTTON",L"Pattern search",365,158,185,24,0,BS_AUTOCHECKBOX);SendMessageW(patternsBox,BM_SETCHECK,BST_CHECKED,0);const wchar_t* labels[]={L"Encode",L"Restore",L"Verify",L"Inspect"};for(int i=0;i<4;++i)control(L"BUTTON",labels[i],15+i*140,185,130,32,10+i);control(L"BUTTON",L"Batch encode...",15,221,130,27,30);control(L"BUTTON",L"Batch short...",155,221,130,27,33);control(L"BUTTON",L"Batch restore...",295,221,130,27,31);control(L"BUTTON",L"Batch verify...",435,221,135,27,32);status=control(L"STATIC",L"Ready — drop a file here.",15,255,555,45,0);control(L"STATIC",L"Threads",15,305,65,22,0);threadsBox=control(L"EDIT",L"8",85,305,65,24,0,WS_BORDER|ES_NUMBER);control(L"STATIC",L"Memory MiB",170,305,100,22,0);memoryBox=control(L"EDIT",L"1024",275,305,85,24,0,WS_BORDER|ES_NUMBER);control(L"BUTTON",L"Cancel",440,305,130,25,20);exhaustiveBox=control(L"BUTTON",L"Exhaustive (slow)",400,135,170,25,0,BS_AUTOCHECKBOX);progressLabel=control(L"STATIC",L"Progress: waiting",15,337,555,24,0);console=control(L"EDIT",L"",15,365,555,210,0,WS_BORDER|WS_VSCROLL|ES_MULTILINE|ES_AUTOVSCROLL|ES_READONLY);SendMessageW(console,EM_SETLIMITTEXT,1000000,0);consoleOriginal=reinterpret_cast<WNDPROC>(SetWindowLongPtrW(console,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(consoleProc)));control(L"STATIC",L"Chain depth",305,585,90,24,0);depthBox=control(L"COMBOBOX",L"",400,585,75,180,0,CBS_DROPDOWNLIST);for(int d=2;d<=8;++d)SendMessageW(depthBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(std::to_wstring(d).c_str()));SendMessageW(depthBox,CB_SETCURSEL,0,0);control(L"BUTTON",L"Clear console",15,585,130,26,21);control(L"BUTTON",L"Copy console",155,585,130,26,22);miniBox=control(L"COMBOBOX",L"",15,615,555,150,0,CBS_DROPDOWNLIST);for(auto m:{L"Minification off",L"Reversible minification",L"PNG text metadata removal (loss budget)"})SendMessageW(miniBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(m));SendMessageW(miniBox,CB_SETCURSEL,0,0);control(L"STATIC",L"RNG shuffle %",15,650,110,24,0);rngSlider=control(TRACKBAR_CLASSW,L"",130,645,330,35,0,TBS_NOTICKS);SendMessageW(rngSlider,TBM_SETRANGE,TRUE,MAKELONG(0,1000));rngValue=control(L"STATIC",L"0.0000%",475,650,95,24,0);control(L"STATIC",L"Lossy % (risk)",15,690,110,24,0);lossSlider=control(TRACKBAR_CLASSW,L"",130,685,330,35,0,TBS_NOTICKS);SendMessageW(lossSlider,TBM_SETRANGEMAX,TRUE,100000);lossValue=control(L"STATIC",L"0.0000%",475,690,95,24,0);profileBox=control(L"COMBOBOX",L"",15,725,140,130,0,CBS_DROPDOWNLIST);for(auto p:{L"Profile 1",L"Profile 2",L"Profile 3"})SendMessageW(profileBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(p));SendMessageW(profileBox,CB_SETCURSEL,0,0);control(L"BUTTON",L"Save profile",165,725,125,26,23);control(L"BUTTON",L"Load profile",300,725,125,26,24);control(L"BUTTON",L"Reset",435,725,135,26,25);control(L"STATIC",L"Dict limit (KiB)",15,759,105,21,0);dictSizeBox=control(L"COMBOBOX",L"",120,755,105,250,0,CBS_DROPDOWNLIST);for(auto k:{16,32,64,128,256,512,1024,2048,4096,8192,16384,32768})SendMessageW(dictSizeBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(std::to_wstring(k).c_str()));SendMessageW(dictSizeBox,CB_SETCURSEL,6,0);dictRawBox=control(L"BUTTON",L"Legacy raw",235,755,105,25,0,BS_AUTOCHECKBOX);manualPatternsBox=control(L"BUTTON",L"Manual + fast patterns",345,755,225,25,0,BS_AUTOCHECKBOX);dictionaryBox=control(L"EDIT",L"",15,782,210,25,0,WS_BORDER|ES_AUTOHSCROLL);control(L"BUTTON",L"Browse",235,782,65,25,26);control(L"BUTTON",L"Clear",305,782,55,25,27);control(L"BUTTON",L"Inspect",365,782,80,25,29);control(L"BUTTON",L"Build many...",455,782,115,25,28);initSettings();loadSettings(0);DragAcceptFiles(h,TRUE);return 0;}case WM_HSCROLL:{SetWindowTextW(rngValue,(percent(int(SendMessageW(rngSlider,TBM_GETPOS,0,0)))+L"%").c_str());SetWindowTextW(lossValue,(percent(int(SendMessageW(lossSlider,TBM_GETPOS,0,0)))+L"%").c_str());return 0;}case WM_COMMAND:if(LOWORD(w)==34)launchAio();else if(LOWORD(w)==33)launchBatch(5);else if(LOWORD(w)>=30&&LOWORD(w)<=32)launchBatch(LOWORD(w)-30);else if(LOWORD(w)==28)buildDictionary();else if(LOWORD(w)==29)inspectDictionary();else if(LOWORD(w)==26)browse(dictionaryBox,false);else if(LOWORD(w)==27)SetWindowTextW(dictionaryBox,L"");else if(LOWORD(w)==23)saveSettings(1+int(SendMessageW(profileBox,CB_GETCURSEL,0,0)));else if(LOWORD(w)==24)loadSettings(1+int(SendMessageW(profileBox,CB_GETCURSEL,0,0)));else if(LOWORD(w)==25)loadSettings(99);else if(LOWORD(w)==1){droppedFiles.clear();browse(input,false);}else if(LOWORD(w)==2)browse(output,true);else if(LOWORD(w)==20&&child){if(batchQueue.active)cancelled=true;else if(TerminateProcess(child,2))cancelled=true;if(batchQueue.active)TerminateProcess(child,2);}else if(LOWORD(w)==21)SetWindowTextW(console,L"");else if(LOWORD(w)==22){SendMessageW(console,EM_SETSEL,0,-1);SendMessageW(console,WM_COPY,0,0);SendMessageW(console,EM_SETSEL,GetWindowTextLengthW(console),GetWindowTextLengthW(console));}else if(LOWORD(w)>=10&&LOWORD(w)<=14)launch(LOWORD(w)-10);return 0;case WM_DROPFILES:acceptDrop(reinterpret_cast<HDROP>(w));return 0;case WM_TIMER:drain();if(child&&WaitForSingleObject(child,0)==WAIT_OBJECT_0){DWORD code=1;GetExitCodeProcess(child,&code);drain(true);CloseHandle(pipeRead);pipeRead=nullptr;append(L"\r\nExit code: "+std::to_wstring(code)+L"\r\n");append(L"Elapsed: "+std::to_wstring((GetTickCount64()-started)/1000.0)+L" seconds\r\n");CloseHandle(child);child=nullptr;KillTimer(h,1);if(batchQueue.active){
 bool stop=cancelled;batchQueue.complete(code==0,stop&&code!=0);
 if(stop||batchQueue.remaining()==0){finishBatch();operationLog.close();}
 else{operationLog.close();startNextBatch();}
}else if(!pendingAio.empty()){
 operationLog.close();
 auto dict=std::filesystem::path(pendingAio)/L"shared.rngdict";
 std::error_code ec;
 if(!cancelled&&code==0&&std::filesystem::is_regular_file(dict,ec)&&!ec){
  auto bytes=std::filesystem::file_size(dict,ec);
  bool no_shared=!ec&&bytes==42;
  if(no_shared)SetWindowTextW(dictionaryBox,L"");
  else SetWindowTextW(dictionaryBox,dict.c_str());
  SendMessageW(patternsBox,BM_SETCHECK,BST_CHECKED,0);
  if(!ec)append(L"Shared dictionary: "+std::to_wstring(bytes)+L" actual bytes"+(no_shared?L" (empty; no dictionary needed)\r\n":L"\r\n"));
  append(L"AIO output folder: "+pendingAio+L"\r\n");
  SetWindowTextW(status,no_shared?L"AIO verified. No dictionary needed; opening output folder.":L"AIO package verified. Dictionary selected; opening output folder.");
  auto opened=ShellExecuteW(h,L"open",pendingAio.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
  if(reinterpret_cast<INT_PTR>(opened)<=32)SetWindowTextW(status,L"AIO package verified. Open the output folder shown above.");
 }else SetWindowTextW(status,cancelled?L"AIO cancelled. No incomplete package published.":L"AIO failed. Check console output.");
 pendingAio.clear();
}else if(!pendingDictionary.empty()){
 operationLog.close();
 std::error_code ec;
 if(!cancelled&&code==0&&std::filesystem::is_regular_file(pendingDictionary,ec)&&!ec){
  SetWindowTextW(dictionaryBox,pendingDictionary.c_str());
  SendMessageW(patternsBox,BM_SETCHECK,BST_CHECKED,0);
  SetWindowTextW(status,L"Dictionary selected. Try patterns-fast or a manual codec.");
 }else{SetWindowTextW(status,cancelled?L"Dictionary build cancelled.":L"Dictionary build failed. Check console output.");}
 pendingDictionary.clear();
}else{operationLog.close();SetWindowTextW(status,cancelled?L"Operation cancelled.":code?L"Operation failed. Check console output.":L"Operation completed successfully.");}}return 0;case WM_DESTROY:saveSettings(0);if(child){TerminateProcess(child,2);CloseHandle(child);}if(pipeRead)CloseHandle(pipeRead);PostQuitMessage(0);return 0;}return DefWindowProcW(h,m,w,l);}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR args,int show){if(std::wstring(args)==L"--version"){MessageBoxW(nullptr,L"RNGSeed " RNGSEED_VERSION_W,L"Version",MB_OK);return 0;}HRESULT com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);INITCOMMONCONTROLSEX ic{sizeof(ic),ICC_BAR_CLASSES};InitCommonControlsEx(&ic);WNDCLASSW wc{};wc.lpfnWndProc=proc;wc.hInstance=instance;wc.lpszClassName=L"RNGSeed24";wc.hCursor=LoadCursor(nullptr,IDC_ARROW);wc.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_BTNFACE+1);RegisterClassW(&wc);HWND h=CreateWindowW(wc.lpszClassName,L"RNGSeed " RNGSEED_VERSION_W,WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX,CW_USEDEFAULT,CW_USEDEFAULT,610,875,nullptr,nullptr,instance,nullptr);if(!h){if(SUCCEEDED(com))CoUninitialize();return 1;}ShowWindow(h,show);MSG msg;while(GetMessageW(&msg,nullptr,0,0)>0){TranslateMessage(&msg);DispatchMessageW(&msg);}if(SUCCEEDED(com))CoUninitialize();return 0;}
