#include "StarException.hpp"
#include <cstdio>
#include <cstring>
#include <stdexcept>

using namespace Star;
STAR_EXCEPTION(TestWorldError, StarException);
STAR_EXCEPTION(TestMemoryError, MemoryException);

int main(int argc,char** argv) {
#ifdef __SWITCH2__
  char const* report="sdmc:/xstarbound-memory-policy-test.log";
  char const* original="sdmc:/xstarbound-memory-policy.fixture";
  char const* failed="sdmc:/xstarbound-memory-policy.fixture.fail";
#else
  char const* report="memory-policy-test.log";
  char const* original="memory-policy.fixture";
  char const* failed="memory-policy.fixture.fail";
#endif
  (void)argc;(void)argv;
  FILE* log=std::fopen(report,"w");if(!log)return 1;
  bool ok=true;
  auto check=[&](bool value,char const* name){std::fprintf(log,"%s: %s\n",value?"PASS":"FAILED",name);ok&=value;};
  std::bad_alloc allocation;
  MemoryException buffer(std::string("buffer allocation failed"),false);
  TestWorldError wrapped("biome",allocation);
  TestWorldError nested("dungeon",wrapped);
  auto copied=nested;auto moved=std::move(copied);
  check(isMemoryError(allocation),"bad_alloc classification");
  check(isMemoryError(buffer)&&isMemoryError(TestMemoryError()),"MemoryException and subtype classification");
  check(isMemoryError(moved),"typed cause survives wrappers and copy/move");
  check(isMemoryError(TestWorldError("asset",buffer)),"wrapped ByteArray-style failure");
  TestWorldError corrupt(std::string("message merely mentions std::bad_alloc"),false);
  check(!isMemoryError(corrupt)&&!isMemoryError(std::runtime_error("bad_alloc")),"no classification from message text");
  FILE* file=std::fopen(original,"wb");
  if(!file){std::fclose(log);return 1;}
  std::fputs("saved world",file);std::fclose(file);std::remove(failed);
  auto recover=[&](auto const& error){
    try {throw error;}
    catch(std::exception const& caught){
      rethrowIfMemoryError(caught);
      std::rename(original,failed);
      if(FILE* replacement=std::fopen(original,"wb")){std::fputs("new world",replacement);std::fclose(replacement);}
    }
  };
  bool rethrown=false;
  try{recover(moved);}catch(TestWorldError const&){rethrown=true;}
  char text[32]{};file=std::fopen(original,"rb");if(file){std::fread(text,1,sizeof(text)-1,file);std::fclose(file);}
  file=std::fopen(failed,"rb");bool renamed=file!=nullptr;if(file)std::fclose(file);
  check(rethrown&&!renamed&&std::strcmp(text,"saved world")==0,"OOM recovery guard preserves original file and rethrows original exception");
  recover(corrupt);
  std::memset(text,0,sizeof(text));file=std::fopen(failed,"rb");if(file){std::fread(text,1,sizeof(text)-1,file);std::fclose(file);}
  check(std::strcmp(text,"saved world")==0,"non-memory failures still reach normal recovery");
  std::remove(original);std::remove(failed);
  std::fprintf(log,"memory-policy-tests=%s\n",ok?"verified":"FAILED");std::fclose(log);return ok?0:1;
}
