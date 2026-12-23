#include "SuzieNativeStructOps.h"
#include "SuziePlugin.h"
#include "UObject/Class.h"
#include "UObject/UnrealType.h"
#include "UObject/WeakObjectPtr.h"

#if ENGINE_MAJOR_VERSION < 5

namespace SuzieNativeStructOps
{
    // Describes the binary layout written by the native Serialize function of the game struct
    struct FNativeStructLayout
    {
        const TCHAR* StructPath;
        // Reflected properties in the order they are written by the game. This is NOT necessarily their declaration order, and not all of them have to be there
        TArray<FName> SerializedProperties;
        // Used instead of the properties for structs that do not have any reflected ones
        void (*SerializeOpaque)(FArchive& Ar, void* Data);
    };

    // FAstroDatumRef: two integers (index and generation) followed by the weak pointer to the owner object
    static void SerializeAstroDatumRef(FArchive& Ar, void* Data)
    {
        uint8* Bytes = static_cast<uint8*>(Data);
        Ar << *reinterpret_cast<int32*>(Bytes);
        Ar << *reinterpret_cast<int32*>(Bytes + 4);
        Ar << *reinterpret_cast<FWeakObjectPtr*>(Bytes + 8);
    }

    // Layouts have been recovered from Serialize functions in Astro-Win64-Shipping.exe, and need to be re-checked if the game changes them
    static const TArray<FNativeStructLayout>& GetLayouts()
    {
        static const TArray<FNativeStructLayout> Layouts = {
            // 13 bytes
            { TEXT("/Script/Astro.ViewTargetBlendParams"), { TEXT("BlendTime"), TEXT("BlendFunction"), TEXT("BlendExponent"), TEXT("bLockOutgoing") }, nullptr },
            // 22 bytes. bExiting and ExitRelativeOffset are never written
            { TEXT("/Script/Astro.AttachmentState"), { TEXT("Actor"), TEXT("MovementMethod"), TEXT("bOwnerIsViewTargetWhileAttached"), TEXT("ViewTargetBlendParams") }, nullptr },
            // 12 bytes
            { TEXT("/Script/Astro.AstroDatumRef"), {}, &SerializeAstroDatumRef },
        };
        return Layouts;
    }

    static void SerializeProperty(FArchive& Ar, const FProperty* Property, void* Value)
    {
        if (const FBoolProperty* BoolProperty = CastField<FBoolProperty>(Property))
        {
            // Written as uint32 by the archive
            bool bValue = BoolProperty->GetPropertyValue(Value);
            Ar << bValue;
            BoolProperty->SetPropertyValue(Value, bValue);
        }
        else if (const FObjectProperty* ObjectProperty = CastField<FObjectProperty>(Property))
        {
            UObject* Object = ObjectProperty->GetObjectPropertyValue(Value);
            Ar << Object;
            ObjectProperty->SetObjectPropertyValue(Value, Object);
        }
        else if (const FStructProperty* StructProperty = CastField<FStructProperty>(Property))
        {
            StructProperty->Struct->SerializeItem(Ar, Value, nullptr);
        }
        else if (Property->IsA<FByteProperty>() || Property->IsA<FEnumProperty>())
        {
            checkf(Property->ElementSize == 1, TEXT("Only byte enums are supported in native structs: %s"), *Property->GetPathName());
            Ar << *static_cast<uint8*>(Value);
        }
        else if (Property->IsA<FFloatProperty>())
        {
            Ar << *static_cast<float*>(Value);
        }
        else
        {
            checkf(false, TEXT("Unsupported property type in native struct: %s"), *Property->GetFullName());
        }
    }

    // Struct is plain memory from the point of view of the engine: it is zero constructed, copied with memcpy and does not need a destructor
    struct FDynamicStructOps final : UScriptStruct::ICppStructOps
    {
        TArray<const FProperty*> Properties;
        void (*SerializeOpaque)(FArchive& Ar, void* Data);

        FDynamicStructOps(const int32 InSize, const int32 InAlignment, TArray<const FProperty*> InProperties, void (*InSerializeOpaque)(FArchive&, void*))
            : ICppStructOps(InSize, InAlignment), Properties(MoveTemp(InProperties)), SerializeOpaque(InSerializeOpaque)
        {
        }

        virtual bool HasSerializer() override { return true; }
        virtual bool Serialize(FArchive& Ar, void* Data) override
        {
            // Only cooked packages have the native layout. Everything else (uncooked assets, including ones saved before this serializer existed, duplication,
            // undo buffer) uses tagged properties, which is what the engine falls back to when we return false.
            // The flag is set on both load and save, so the assets cooked by the editor will be written in the format game expects
            if (!Ar.IsFilterEditorOnly())
            {
                return false;
            }
            if (SerializeOpaque)
            {
                SerializeOpaque(Ar, Data);
                return true;
            }
            for (const FProperty* Property : Properties)
            {
                SerializeProperty(Ar, Property, Property->ContainerPtrToValuePtr<void>(Data));
            }
            return true;
        }

        virtual bool HasZeroConstructor() override { return true; }
        virtual bool IsPlainOldData() override { return true; }
        // Structs without properties would always compare equal otherwise
        virtual bool HasIdentical() override { return SerializeOpaque != nullptr; }
        virtual bool Identical(const void* A, const void* B, uint32 PortFlags, bool& bOutResult) override
        {
            bOutResult = FMemory::Memcmp(A, B, GetSize()) == 0;
            return true;
        }
        virtual EPropertyFlags GetComputedPropertyFlags() const override
        {
            // Engine sets CPF_HasGetValueTypeHash for the structs without the native ops, so keep it
            return CPF_IsPlainOldData | CPF_NoDestructor | CPF_ZeroConstructor | CPF_HasGetValueTypeHash;
        }

        // Everything below is not used by dynamic structs
        virtual bool HasNoopConstructor() override { return false; }
        virtual void Construct(void* Dest) override { FMemory::Memzero(Dest, GetSize()); }
        virtual void ConstructForTests(void* Dest) override { FMemory::Memzero(Dest, GetSize()); }
        virtual bool HasDestructor() override { return false; }
        virtual void Destruct(void* Dest) override {}
        virtual bool HasStructuredSerializer() override { return false; }
        virtual bool Serialize(FStructuredArchive::FSlot Slot, void* Data) override { return false; }
        virtual bool HasPostSerialize() override { return false; }
        virtual void PostSerialize(const FArchive& Ar, void* Data) override {}
        virtual bool HasNetSerializer() override { return false; }
        virtual bool HasNetSharedSerialization() override { return false; }
        virtual bool NetSerialize(FArchive& Ar, class UPackageMap* Map, bool& bOutSuccess, void* Data) override { return false; }
        virtual bool HasNetDeltaSerializer() override { return false; }
        virtual bool NetDeltaSerialize(FNetDeltaSerializeInfo& DeltaParms, void* Data) override { return false; }
        virtual bool HasPostScriptConstruct() override { return false; }
        virtual void PostScriptConstruct(void* Data) override {}
        virtual bool HasCopy() override { return false; }
        virtual bool Copy(void* Dest, void const* Src, int32 ArrayDim) override { return false; }
        virtual bool HasExportTextItem() override { return false; }
        virtual bool ExportTextItem(FString& ValueStr, const void* PropertyValue, const void* DefaultValue, UObject* Parent, int32 PortFlags, UObject* ExportRootScope) override { return false; }
        virtual bool HasImportTextItem() override { return false; }
        virtual bool ImportTextItem(const TCHAR*& Buffer, void* Data, int32 PortFlags, UObject* OwnerObject, FOutputDevice* ErrorText) override { return false; }
        virtual bool HasAddStructReferencedObjects() override { return false; }
        virtual TPointerToAddStructReferencedObjects AddStructReferencedObjects() override { return nullptr; }
        virtual bool HasSerializeFromMismatchedTag() override { return false; }
        virtual bool HasStructuredSerializeFromMismatchedTag() override { return false; }
        virtual bool SerializeFromMismatchedTag(FPropertyTag const& Tag, FArchive& Ar, void* Data) override { return false; }
        virtual bool StructuredSerializeFromMismatchedTag(FPropertyTag const& Tag, FStructuredArchive::FSlot Slot, void* Data) override { return false; }
        virtual bool HasGetTypeHash() override { return false; }
        virtual uint32 GetStructTypeHash(const void* Src) override { return 0; }
        virtual bool IsAbstract() const override { return false; }
    };
}

bool FSuzieNativeStructOps::TryAttachNativeSerializer(UScriptStruct* Struct)
{
    using namespace SuzieNativeStructOps;

    const FString StructPath = Struct->GetPathName();
    const FNativeStructLayout* Layout = GetLayouts().FindByPredicate([&](const FNativeStructLayout& It) { return StructPath == It.StructPath; });
    // Struct ops are looked up by name without a package, so do not replace the ones that belong to some native struct
    if (Layout == nullptr || Struct->GetCppStructOps() != nullptr)
    {
        return false;
    }

    // Our ops treat the struct as plain memory, which is only safe if none of the properties own anything.
    // Do not check for CPF_IsPlainOldData here: dynamic bool properties do not have it because they are not marked as native bools
    for (TFieldIterator<FProperty> It(Struct); It; ++It)
    {
        if (!It->HasAnyPropertyFlags(CPF_NoDestructor))
        {
            UE_LOG(LogSuzie, Error, TEXT("Native serializer for %s cannot be used: property %s needs a destructor"), *StructPath, *It->GetName());
            return false;
        }
    }

    TArray<const FProperty*> Properties;
    for (const FName& PropertyName : Layout->SerializedProperties)
    {
        const FProperty* Property = Struct->FindPropertyByName(PropertyName);
        if (Property == nullptr)
        {
            UE_LOG(LogSuzie, Error, TEXT("Native serializer for %s is out of date: property %s does not exist"), *StructPath, *PropertyName.ToString());
            return false;
        }
        Properties.Add(Property);
    }
    if (Layout->SerializeOpaque && Struct->GetPropertiesSize() != 16)
    {
        UE_LOG(LogSuzie, Error, TEXT("Native serializer for %s is out of date: unexpected size %d"), *StructPath, Struct->GetPropertiesSize());
        return false;
    }

    // Engine requires size of the native struct to include the tail padding
    const int32 StructureSize = Struct->GetStructureSize();
    Struct->SetPropertiesSize(StructureSize);

    // Ops are owned by the engine after this call. Struct has to forget that it had no ops and pick up the new ones
    UScriptStruct::DeferCppStructOps(Struct->GetFName(), new FDynamicStructOps(StructureSize, Struct->GetMinAlignment(), MoveTemp(Properties), Layout->SerializeOpaque));
    Struct->ClearCppStructOps();
    Struct->PrepareCppStructOps();
    return true;
}

#else

bool FSuzieNativeStructOps::TryAttachNativeSerializer(UScriptStruct* Struct)
{
    return false;
}

#endif
