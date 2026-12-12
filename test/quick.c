// Test helper: a process that exits immediately (far shorter than the 300 ms
// polling interval), so it can only be noticed through ETW.
// Build: cl /nologo /O1 quick.c
int main(void) { return 0; }
