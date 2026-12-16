#pragma once

#include "ui/layout/theme.hpp"

#include "include/core/SkCanvas.h"
#include "include/core/SkRect.h"

namespace rdm {

enum class IconId {
    FilePlus,
    Link,
    Play,
    Pause,
    PauseAll,
    Trash,
    Settings,
    Search,
    ArrowDown,
    ArrowUp,
    Network,
    ChevronUp,
    ChevronDown,
    ChevronRight,
    Layers,
    CheckCircle,
    PauseCircle,
    Activity,
    AlertTriangle,
    Refresh,
    Folder,
    Copy,
    Tag,
    Plus,
    Minus,
    SpeedLimit,
    Info,
    Globe,
    FileText,
    BarChart,
    ArrowUpDown,
    Shield,
    Clock,
    Queue,
    Clipboard,
    CircleDown,
    CircleStop,
    StopHand,
    TrashCheck,
    QueueStart,
    QueueStop,
    FileArchive,
    FileAudio,
    FileVideo,
    FileProgram,
    FolderCheck,
    Close,
};

void DrawIcon(SkCanvas* canvas, IconId id, SkRect bounds, ColorRgba color,
              float stroke_width = 1.75F);

} // namespace rdm
