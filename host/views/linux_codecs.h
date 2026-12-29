#ifndef THB_LINUX_CODECS_H
#define THB_LINUX_CODECS_H

// Gets the decoders of H.264 and AAC if the engine came without them. They are
// there from the next start on. See packaging/get-codecs.sh.
void GetCodecs();

#endif
