// Language packs (ps3_language.cpp)
#pragma once
#include <string>
std::string language_of(const std::string& name);       // the language a zip of this name holds, or nothing
const char* language_name(const std::string& code);
bool language_install(const std::string& zip, const std::string& code);
void language_choose(const std::string& code);          // for the next start
void language_start();                                  // before the disc is opened
