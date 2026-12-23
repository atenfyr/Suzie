#pragma once

#include "CoreMinimal.h"

class UScriptStruct;

/**
 * Some game structs have a hand written C++ Serialize function (TStructOpsTypeTraits::WithSerializer, visible as STRUCT_SerializeNative in the dump).
 * Cooked assets store such structs as a raw blob rather than as tagged properties, and the blob layout is not a part of the reflection data.
 * Reading that blob as tagged properties desyncs the archive and crashes the editor, so the layouts have to be described by hand here.
 */
class FSuzieNativeStructOps
{
public:
    /**
     * Attaches a native serializer to the dynamic struct if its layout is known. Struct must already be linked and have its final size.
     * Returns false if the layout of this struct is not known, in which case the struct is left untouched.
     */
    static bool TryAttachNativeSerializer(UScriptStruct* Struct);
};
