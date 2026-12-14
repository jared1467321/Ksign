#include "PlatformCompatibility.h"
#include <stdio.h>
#include <string.h>

typedef struct { size_t offset, size; } Slice;

enum {
    ARM64_CPU_TYPE = 0x0100000c,
    IOS_26_5_SDK = 0x001a0500
};

static uint32_t read32(const uint8_t *p, int big) {
    uint32_t value = 0;
    for (int i = 0; i < 4; ++i) value |= (uint32_t)p[i] << ((big ? 3 - i : i) * 8);
    return value;
}

static uint64_t read64(const uint8_t *p, int big) {
    uint64_t value = 0;
    for (int i = 0; i < 8; ++i) value |= (uint64_t)p[i] << ((big ? 7 - i : i) * 8);
    return value;
}

static void write32(uint8_t *p, uint32_t value, int big) {
    for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(value >> ((big ? 3 - i : i) * 8));
}

static int thinMagic(uint32_t magic) {
    return magic == 0xfeedface || magic == 0xfeedfacf || magic == 0xcefaedfe || magic == 0xcffaedfe;
}

static int fatMagic(uint32_t magic) {
    return magic == 0xcafebabe || magic == 0xcafebabf || magic == 0xbebafeca || magic == 0xbfbafeca;
}

int KsignHasMachOMagic(const void *bytes, size_t size) {
    if (size < 4) return 0;
    uint32_t magic = read32(bytes, 1);
    return thinMagic(magic) || fatMagic(magic);
}

static int fail(char *error, size_t size, const char *message) {
    if (error && size) snprintf(error, size, "%s", message);
    return -1;
}

static int hasOveralignedCommonSection(const uint8_t *segment, uint32_t length, int big) {
    static const char data[16] = "__DATA";
    static const char common[16] = "__common";
    const uint32_t segmentSize = 72, sectionSize = 80;
    if (length < segmentSize || memcmp(segment + 8, data, sizeof(data)) != 0) return 0;
    uint32_t count = read32(segment + 64, big);
    if (count > (length - segmentSize) / sectionSize) return 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *section = segment + segmentSize + i * sectionSize;
        if (memcmp(section, common, sizeof(common)) == 0 &&
            memcmp(section + 16, data, sizeof(data)) == 0 &&
            (read32(section + 64, big) & 0xff) == 1 && // S_ZEROFILL
            read32(section + 48, big) == 0 && read32(section + 52, big) == 15 &&
            (read64(section + 32, big) & 0x7fff) == 0 && read64(section + 40, big) != 0)
            return 1;
    }
    return 0;
}

static void remapSwiftUIControlSize(uint8_t *fixups, size_t size, uint32_t swiftUIOrdinal) {
    #define TVOS_CONTROL_SIZE "_$s7SwiftUI17EnvironmentValuesVAAE11controlSizeAA07ControlF0"
    #define IOS_CONTROL_SIZE "_$s7SwiftUI17EnvironmentValuesV11controlSizeAA07ControlF0"
    static const struct { const char *from, *to; } names[] = {
        {TVOS_CONTROL_SIZE "Ovg", IOS_CONTROL_SIZE "Ovg"},
        {TVOS_CONTROL_SIZE "OvpMV", IOS_CONTROL_SIZE "OvpMV"},
        {TVOS_CONTROL_SIZE "Ovs", IOS_CONTROL_SIZE "Ovs"}
    };
    #undef TVOS_CONTROL_SIZE
    #undef IOS_CONTROL_SIZE
    const size_t nameCount = sizeof(names) / sizeof(names[0]);
    if (size < 28 || read32(fixups, 0) != 0 || read32(fixups + 24, 0) != 0) return;
    uint32_t importOffset = read32(fixups + 8, 0), symbolOffset = read32(fixups + 12, 0);
    uint32_t count = read32(fixups + 16, 0), format = read32(fixups + 20, 0);
    if (format < 1 || format > 3 || importOffset < 28 || symbolOffset < importOffset || symbolOffset > size)
        return;
    size_t stride = 4u << (format - 1);
    int wide = format == 3; // DYLD_CHAINED_IMPORT_ADDEND64
    if (count > (symbolOffset - importOffset) / stride || swiftUIOrdinal > (wide ? 0xfff0 : 0xf0))
        return;

    uint8_t *pool = fixups + symbolOffset;
    size_t poolSize = size - symbolOffset;
    uint32_t offsets[] = {UINT32_MAX, UINT32_MAX, UINT32_MAX};
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *entry = fixups + importOffset + i * stride;
        uint32_t nameOffset = wide ? read32(entry + 4, 0) : read32(entry, 0) >> 9;
        uint32_t ordinal = read32(entry, 0) & (wide ? 0xffff : 0xff);
        if (nameOffset >= poolSize) return;
        if (ordinal != swiftUIOrdinal || (nameOffset > 0 && pool[nameOffset - 1] != 0)) continue;
        for (size_t j = 0; j < nameCount; ++j) {
            size_t length = strlen(names[j].from) + 1;
            if (length > poolSize - nameOffset || memcmp(pool + nameOffset, names[j].from, length) != 0)
                continue;
            if (offsets[j] != UINT32_MAX && offsets[j] != nameOffset) return;
            offsets[j] = nameOffset;
        }
    }

    // The symbol pool may share suffixes or references across ordinals.
    // Preserve any string with a conflicting reference and skip the remap.
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *entry = fixups + importOffset + i * stride;
        uint32_t nameOffset = wide ? read32(entry + 4, 0) : read32(entry, 0) >> 9;
        uint32_t ordinal = read32(entry, 0) & (wide ? 0xffff : 0xff);
        for (size_t j = 0; j < nameCount; ++j) {
            if (offsets[j] == UINT32_MAX || nameOffset < offsets[j]) continue;
            if (nameOffset == offsets[j] && ordinal != swiftUIOrdinal) return;
            if (nameOffset > offsets[j] && nameOffset - offsets[j] <= strlen(names[j].from)) return;
        }
    }
    for (size_t j = 0; j < nameCount; ++j) {
        if (offsets[j] == UINT32_MAX) continue;
        size_t length = strlen(names[j].to);
        memcpy(pool + offsets[j], names[j].to, length);
        memset(pool + offsets[j] + length, 0, strlen(names[j].from) - length);
    }
}

static void remapTVOSSwiftUIImports(uint8_t *bytes, size_t size, size_t commandsEnd) {
    static const char swiftUIPath[] = "/System/Library/Frameworks/SwiftUI.framework/SwiftUI";
    static const char linkEditName[16] = "__LINKEDIT";
    uint32_t ordinal = 0, swiftUIOrdinal = 0;
    const uint8_t *fixups = NULL, *linkEdit = NULL;
    for (size_t cursor = 32; cursor < commandsEnd;) {
        const uint8_t *command = bytes + cursor;
        uint32_t kind = read32(command, 0), length = read32(command + 4, 0);
        if (kind == 0xc || kind == 0x80000018 || kind == 0x8000001f || kind == 0x80000023) {
            ++ordinal;
            if (length < 24) return;
            uint32_t nameOffset = read32(command + 8, 0);
            if (nameOffset < 24 || nameOffset >= length) return;
            if (sizeof(swiftUIPath) <= length - nameOffset &&
                memcmp(command + nameOffset, swiftUIPath, sizeof(swiftUIPath)) == 0) {
                if (swiftUIOrdinal) return;
                swiftUIOrdinal = ordinal;
            }
        } else if (kind == 0x80000034) { // LC_DYLD_CHAINED_FIXUPS
            if (fixups || length != 16) return;
            fixups = command;
        } else if (kind == 0x19 && length >= 72 && memcmp(command + 8, linkEditName, sizeof(linkEditName)) == 0) {
            if (linkEdit) return;
            linkEdit = command;
        }
        cursor += length;
    }
    if (!swiftUIOrdinal || !fixups || !linkEdit) return;
    uint64_t linkEditOffset = read64(linkEdit + 40, 0), linkEditSize = read64(linkEdit + 48, 0);
    uint32_t offset = read32(fixups + 8, 0), length = read32(fixups + 12, 0);
    if (linkEditOffset < commandsEnd || linkEditOffset > size || linkEditSize > size - linkEditOffset ||
        offset < linkEditOffset || offset - linkEditOffset > linkEditSize ||
        length > linkEditSize - (offset - linkEditOffset))
        return;
    remapSwiftUIControlSize(bytes + offset, length, swiftUIOrdinal);
}

static int patchSlice(uint8_t *bytes, size_t size, uint32_t minimumOS, uint32_t sdk,
                      int apply, char *error, size_t errorSize) {
    if (size < 28) return fail(error, errorSize, "Truncated Mach-O header.");
    uint32_t magic = read32(bytes, 1);
    if (!thinMagic(magic)) return fail(error, errorSize, "Invalid Mach-O slice.");
    int big = magic == 0xfeedface || magic == 0xfeedfacf;
    int wide = magic == 0xfeedfacf || magic == 0xcffaedfe;
    size_t headerSize = wide ? 32 : 28;
    if (size < headerSize) return fail(error, errorSize, "Truncated Mach-O header.");
    uint32_t count = read32(bytes + 16, big), commandBytes = read32(bytes + 20, big);
    if (commandBytes > size - headerSize || commandBytes > 4 * 1024 * 1024 ||
        count > commandBytes / 8 || count > 65536)
        return fail(error, errorSize, "Invalid Mach-O load command table.");

    size_t cursor = headerSize, end = headerSize + commandBytes;
    unsigned platforms = 0;
    int changed = 0;
    int wasTVOS = 0;
    uint8_t *convertedSDKField = NULL;
    uint32_t convertedSDK = sdk;
    int checkFrameworkAlignment = apply && wide && read32(bytes + 4, big) == ARM64_CPU_TYPE &&
        read32(bytes + 12, big) == 6 && // MH_DYLIB
        (sdk >> 16) == 27 && minimumOS <= IOS_26_5_SDK;
    for (uint32_t i = 0; i < count; ++i) {
        if (end - cursor < 8) return fail(error, errorSize, "Truncated Mach-O load command.");
        uint8_t *command = bytes + cursor;
        uint32_t kind = read32(command, big), length = read32(command + 4, big);
        if (length < 8 || length > end - cursor || length % (wide ? 8 : 4))
            return fail(error, errorSize, "Invalid Mach-O load command size.");

        if (kind == 0x32) { // LC_BUILD_VERSION
            if (length < 24 || read32(command + 20, big) > (length - 24) / 8)
                return fail(error, errorSize, "Invalid LC_BUILD_VERSION.");
            ++platforms;
            uint32_t platform = read32(command + 8, big);
            // Known device/simulator platforms, including visionOS (11/12).
            // Unknown future platforms must not be silently relabeled.
            if (platform == 0 || platform > 12)
                return fail(error, errorSize, "Unsupported Mach-O platform identifier.");
            if (platform != 2) {
                changed = 1;
                wasTVOS = platform == 3;
                if (apply) {
                    write32(command + 8, 2, big); // PLATFORM_IOS
                    write32(command + 12, minimumOS, big);
                    convertedSDKField = command + 16;
                }
            } else if (read32(command + 12, big) > minimumOS) {
                // A foreign app may embed an iOS framework with a higher floor.
                // This parser only runs inside an activated compatibility shim.
                changed = 1;
                if (apply) write32(command + 12, minimumOS, big);
            }
        } else if (kind == 0x24 || kind == 0x25 || kind == 0x2f || kind == 0x30) {
            // The legacy version-min commands have the same 16-byte layout.
            if (length != 16) return fail(error, errorSize, "Invalid version-min command.");
            ++platforms;
            if (kind != 0x25) {
                changed = 1;
                wasTVOS = kind == 0x2f;
                if (apply) {
                    write32(command, 0x25, big); // LC_VERSION_MIN_IPHONEOS
                    write32(command + 8, minimumOS, big);
                    convertedSDKField = command + 12;
                }
            } else if (read32(command + 8, big) > minimumOS) {
                changed = 1;
                if (apply) write32(command + 8, minimumOS, big);
            }
        } else if (kind == 0x21 || kind == 0x2c) { // LC_ENCRYPTION_INFO[_64]
            if (length < (kind == 0x2c ? 24u : 20u))
                return fail(error, errorSize, "Invalid Mach-O encryption command.");
            if (read32(command + 16, big) != 0)
                return fail(error, errorSize, "Encrypted executables cannot be converted by a platform metadata shim.");
        } else if (kind == 0x19 && checkFrameworkAlignment && convertedSDK == sdk &&
                   hasOveralignedCommonSection(command, length, big)) {
            // iOS 27 rejects this legacy section when the converted image claims
            // SDK 27. Keep the layout intact and use the validated SDK 26.5 stamp.
            convertedSDK = IOS_26_5_SDK;
        }
        cursor += length;
    }
    if (cursor != end || platforms > 1)
        return fail(error, errorSize, "Ambiguous Mach-O platform or load command table.");
    if (convertedSDKField) write32(convertedSDKField, convertedSDK, big);
    if (apply && wasTVOS && wide && !big && read32(bytes + 4, 0) == ARM64_CPU_TYPE)
        remapTVOSSwiftUIImports(bytes, size, end);
    return changed;
}

int KsignPatchPlatformMetadata(void *buffer, size_t size, uint32_t minimumOS,
                               uint32_t sdk, char *error, size_t errorSize) {
    if (error && errorSize) error[0] = '\0';
    if (!KsignHasMachOMagic(buffer, size)) return 0;
    if (!minimumOS || sdk < minimumOS) return fail(error, errorSize, "Invalid target iOS version.");
    uint8_t *bytes = buffer;
    uint32_t magic = read32(bytes, 1);
    Slice slices[64] = {{0, size}};
    uint32_t count = 1;
    if (fatMagic(magic)) {
        if (size < 8) return fail(error, errorSize, "Truncated universal Mach-O header.");
        int big = magic == 0xcafebabe || magic == 0xcafebabf;
        int wide = magic == 0xcafebabf || magic == 0xbfbafeca;
        size_t entrySize = wide ? 32 : 20;
        count = read32(bytes + 4, big);
        if (!count || count > 64 || count > (size - 8) / entrySize)
            return fail(error, errorSize, "Invalid universal Mach-O slice table.");
        size_t tableEnd = 8 + count * entrySize;
        for (uint32_t i = 0; i < count; ++i) {
            const uint8_t *entry = bytes + 8 + i * entrySize;
            uint64_t offset = wide ? read64(entry + 8, big) : read32(entry + 8, big);
            uint64_t length = wide ? read64(entry + 16, big) : read32(entry + 12, big);
            uint32_t align = read32(entry + (wide ? 24 : 16), big);
            if (offset < tableEnd || offset > size || !length || length > size - offset ||
                align > 63 || (offset & ((UINT64_C(1) << align) - 1)))
                return fail(error, errorSize, "Invalid universal Mach-O slice range.");
            slices[i] = (Slice){(size_t)offset, (size_t)length};
            for (uint32_t j = 0; j < i; ++j) {
                if (offset < slices[j].offset + slices[j].size && slices[j].offset < offset + length)
                    return fail(error, errorSize, "Overlapping universal Mach-O slices.");
            }
            if (length < 12 || !thinMagic(read32(bytes + offset, 1)))
                return fail(error, errorSize, "Invalid universal Mach-O slice header.");
            int sliceBig = read32(bytes + offset, 1) == 0xfeedface || read32(bytes + offset, 1) == 0xfeedfacf;
            if (read32(entry, big) != read32(bytes + offset + 4, sliceBig) ||
                ((read32(entry + 4, big) ^ read32(bytes + offset + 8, sliceBig)) & 0x00ffffffu))
                return fail(error, errorSize, "Universal Mach-O architecture table does not match its slice.");
        }
    }

    // No file bytes change if any slice or command is malformed/encrypted.
    int changed = 0;
    for (uint32_t i = 0; i < count; ++i) {
        int result = patchSlice(bytes + slices[i].offset, slices[i].size, minimumOS, sdk, 0, error, errorSize);
        if (result < 0) return -1;
        changed += result;
    }
    if (changed) {
        for (uint32_t i = 0; i < count; ++i)
            patchSlice(bytes + slices[i].offset, slices[i].size, minimumOS, sdk, 1, error, errorSize);
    }
    return changed;
}
