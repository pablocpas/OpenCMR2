#ifndef _FILE_BUFFER_H
#define _FILE_BUFFER_H

#include "BFL.h"

class CFileBuffer
{
public:
    static void *AllocateLockedBuffer(size_t size);
    static void *ReallocateLockedBuffer(void *buffer, size_t iSize);
    static void *GetGenericFileBuffer(char *fileName, BOOL isLocalFile);
    static void FreeGenericFileBuffer(void *buffer);

    // Mode string passed to gzopen ("rb"); never changed.
    // GLOBAL: CMR2 0x00520f1c
    static char m_gzOpenMode[4];
    // Retry counter of the gzopen loop of GetGenericFileBuffer (gives up at 50).
    // GLOBAL: CMR2 0x0066461c
    static int m_gzOpenRetries;
    // Retry counter of the CreateFileA/ReadFile fallback of GetGenericFileBuffer
    // (gives up at 50 reads).
    // GLOBAL: CMR2 0x00664620
    static int m_fileReadRetries;
};

#endif
