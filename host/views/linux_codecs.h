#ifndef THB_LINUX_CODECS_H
#define THB_LINUX_CODECS_H

// Gets the decoders of H.264 and AAC if the engine came without them, and starts
// the program again with them. That is why it comes before the engine starts.
// See packaging/get-codecs.sh.
void GetCodecs(char* argv[]);

#endif
