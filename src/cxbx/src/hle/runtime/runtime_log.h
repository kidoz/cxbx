#pragma once

bool EmuGetLogFile(char* path, unsigned long capacity);
void EmuConfigureLogFile(const char* fallback = nullptr);
