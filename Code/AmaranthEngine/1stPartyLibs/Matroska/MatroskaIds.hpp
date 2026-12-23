#pragma once

#include "../EBML/Identifier.hpp"


// Matroska element IDs (from the Matroska specification)
namespace Amaranth::Matroska::ids
{
    // Top-level elements
    inline constexpr EBML::Identifier Segment{0x18538067};
    inline constexpr EBML::Identifier SeekHead{0x114D9B74};
    inline constexpr EBML::Identifier Info{0x1549A966};
    inline constexpr EBML::Identifier Tracks{0x1654AE6B};
    inline constexpr EBML::Identifier Cluster{0x1F43B675};
    inline constexpr EBML::Identifier Cues{0x1C53BB6B};
    inline constexpr EBML::Identifier Attachments{0x1941A469};
    inline constexpr EBML::Identifier Chapters{0x1043A770};
    inline constexpr EBML::Identifier Tags{0x1254C367};

    // Info elements
    inline constexpr EBML::Identifier TimecodeScale{0x2AD7B1};
    inline constexpr EBML::Identifier Duration{0x4489};
    inline constexpr EBML::Identifier MuxingApp{0x4D80};
    inline constexpr EBML::Identifier WritingApp{0x5741};
    inline constexpr EBML::Identifier DateUTC{0x4461};
    inline constexpr EBML::Identifier SegmentUID{0x73A4};
    inline constexpr EBML::Identifier SegmentFilename{0x7384};
    inline constexpr EBML::Identifier PrevUID{0x73CB};
    inline constexpr EBML::Identifier PrevFilename{0x7383};
    inline constexpr EBML::Identifier NextUID{0x73EB};
    inline constexpr EBML::Identifier NextFilename{0x7382};
    inline constexpr EBML::Identifier SegmentFamily{0x4444};
    inline constexpr EBML::Identifier ChapterTranslate{0x6924};
    inline constexpr EBML::Identifier TimecodeScaleDenominator{0x2AD7B3};
    inline constexpr EBML::Identifier Title{0x7BA9};

    // Track elements
    inline constexpr EBML::Identifier TrackEntry{0xAE};
    inline constexpr EBML::Identifier TrackNumber{0xD7};
    inline constexpr EBML::Identifier TrackUID{0x73C5};
    inline constexpr EBML::Identifier TrackType{0x83};
    inline constexpr EBML::Identifier TrackEnabled{0xB9};
    inline constexpr EBML::Identifier TrackDefault{0xBA};
    inline constexpr EBML::Identifier TrackForced{0x55AA};
    inline constexpr EBML::Identifier TrackLacing{0x9C};
    inline constexpr EBML::Identifier MinCache{0x6DE7};
    inline constexpr EBML::Identifier MaxCache{0x6DF8};
    inline constexpr EBML::Identifier DefaultDuration{0x23E383};
    inline constexpr EBML::Identifier DefaultDecodedFieldDuration{0x234E7A};
    inline constexpr EBML::Identifier TrackTimecodeScale{0x23314F};
    inline constexpr EBML::Identifier TrackOffset{0x537F};
    inline constexpr EBML::Identifier MaxBlockAdditionID{0x55EE};
    inline constexpr EBML::Identifier Name{0x536E};
    inline constexpr EBML::Identifier Language{0x22B59C};
    inline constexpr EBML::Identifier CodecID{0x86};
    inline constexpr EBML::Identifier CodecPrivate{0x63A2};
    inline constexpr EBML::Identifier CodecName{0x258688};
    inline constexpr EBML::Identifier CodecDecodeAll{0xAA};
    inline constexpr EBML::Identifier TrackOverlay{0x6FAB};
    inline constexpr EBML::Identifier CodecDelay{0x56AA};
    inline constexpr EBML::Identifier SeekPreRoll{0x56BB};

    // Video elements
    inline constexpr EBML::Identifier Video{0xE0};
    inline constexpr EBML::Identifier FlagInterlaced{0x9A};
    inline constexpr EBML::Identifier FieldOrder{0x9D};
    inline constexpr EBML::Identifier StereoMode{0x53B8};
    inline constexpr EBML::Identifier AlphaMode{0x53C0};
    inline constexpr EBML::Identifier OldStereoMode{0x53B9};
    inline constexpr EBML::Identifier PixelWidth{0xB0};
    inline constexpr EBML::Identifier PixelHeight{0xBA};
    inline constexpr EBML::Identifier PixelCropBottom{0x54AA};
    inline constexpr EBML::Identifier PixelCropTop{0x54BB};
    inline constexpr EBML::Identifier PixelCropLeft{0x54CC};
    inline constexpr EBML::Identifier PixelCropRight{0x54DD};
    inline constexpr EBML::Identifier DisplayWidth{0x54B0};
    inline constexpr EBML::Identifier DisplayHeight{0x54BA};
    inline constexpr EBML::Identifier DisplayUnit{0x54B2};
    inline constexpr EBML::Identifier AspectRatioType{0x54B3};
    inline constexpr EBML::Identifier ColorSpace{0x2EB524};
    inline constexpr EBML::Identifier GammaValue{0x2FB523};
    inline constexpr EBML::Identifier FrameRate{0x2383E3};

    // Audio elements
    inline constexpr EBML::Identifier Audio{0xE1};
    inline constexpr EBML::Identifier SamplingFrequency{0xB5};
    inline constexpr EBML::Identifier OutputSamplingFrequency{0x78B5};
    inline constexpr EBML::Identifier Channels{0x9F};
    inline constexpr EBML::Identifier BitDepth{0x6264};

    // Cluster elements
    inline constexpr EBML::Identifier Timecode{0xE7};
    inline constexpr EBML::Identifier SilentTracks{0x5854};
    inline constexpr EBML::Identifier SilentTrackNumber{0x58D7};
    inline constexpr EBML::Identifier Position{0xA7};
    inline constexpr EBML::Identifier PrevSize{0xAB};
    inline constexpr EBML::Identifier BlockGroup{0xA0};
    inline constexpr EBML::Identifier Block{0xA1};
    inline constexpr EBML::Identifier BlockVirtual{0xA2};
    inline constexpr EBML::Identifier SimpleBlock{0xA3};
    inline constexpr EBML::Identifier BlockAdditions{0x75A1};
    inline constexpr EBML::Identifier BlockMore{0xA6};
    inline constexpr EBML::Identifier BlockAddID{0xEE};
    inline constexpr EBML::Identifier BlockAdditional{0xA5};
    inline constexpr EBML::Identifier BlockDuration{0x9B};
    inline constexpr EBML::Identifier ReferenceBlock{0xFB};
    inline constexpr EBML::Identifier ReferenceVirtual{0xFD};
    inline constexpr EBML::Identifier CodecState{0xA4};
    inline constexpr EBML::Identifier DiscardPadding{0x75A2};
    inline constexpr EBML::Identifier Slices{0x85};
    inline constexpr EBML::Identifier TimeSlice{0x8E};
    inline constexpr EBML::Identifier LaceNumber{0xCC};

    // Cues elements
    inline constexpr EBML::Identifier CuePoint{0xBB};
    inline constexpr EBML::Identifier CueTime{0xB3};
    inline constexpr EBML::Identifier CueTrackPositions{0xB7};
    inline constexpr EBML::Identifier CueTrack{0xF7};
    inline constexpr EBML::Identifier CueClusterPosition{0xF1};
    inline constexpr EBML::Identifier CueRelativePosition{0xF0};
    inline constexpr EBML::Identifier CueDuration{0xB2};
    inline constexpr EBML::Identifier CueBlockNumber{0x5378};
    inline constexpr EBML::Identifier CueCodecState{0xEA};
    inline constexpr EBML::Identifier CueReference{0xDB};
    inline constexpr EBML::Identifier CueReferenceTime{0x96};

    // SeekHead elements
    inline constexpr EBML::Identifier Seek{0x4DBB};
    inline constexpr EBML::Identifier SeekID{0x53AB};
    inline constexpr EBML::Identifier SeekPosition{0x53AC};

    // Attachments
    inline constexpr EBML::Identifier AttachedFile{0x61A7};
    inline constexpr EBML::Identifier FileDescription{0x467E};
    inline constexpr EBML::Identifier FileName{0x466E};
    inline constexpr EBML::Identifier FileMediaType{0x4660};
    inline constexpr EBML::Identifier FileData{0x465C};
    inline constexpr EBML::Identifier FileUID{0x46AE};

    // Chapters
    inline constexpr EBML::Identifier EditionEntry{0x45B9};
    inline constexpr EBML::Identifier ChapterAtom{0xB6};
    inline constexpr EBML::Identifier ChapterUID{0x73C4};
    inline constexpr EBML::Identifier ChapterTimeStart{0x91};
    inline constexpr EBML::Identifier ChapterTimeEnd{0x92};
    inline constexpr EBML::Identifier ChapterDisplay{0x80};
    inline constexpr EBML::Identifier ChapString{0x85};
    inline constexpr EBML::Identifier ChapLanguage{0x437C};

    // Tags
    inline constexpr EBML::Identifier Tag{0x7373};
    inline constexpr EBML::Identifier Targets{0x63C0};
    inline constexpr EBML::Identifier TargetTypeValue{0x68CA};
    inline constexpr EBML::Identifier SimpleTag{0x67C8};
    inline constexpr EBML::Identifier TagName{0x45A3};
    inline constexpr EBML::Identifier TagString{0x4487};

    // Content encoding (encryption/compression)
    inline constexpr EBML::Identifier ContentEncodings{0x6D80};
    inline constexpr EBML::Identifier ContentEncoding{0x6240};
    inline constexpr EBML::Identifier ContentEncodingOrder{0x5031};
    inline constexpr EBML::Identifier ContentEncodingScope{0x5032};
    inline constexpr EBML::Identifier ContentEncodingType{0x5033};
    inline constexpr EBML::Identifier ContentEncryption{0x5035};

    // Video color/projection metadata (HDR, 360 video)
    inline constexpr EBML::Identifier Colour{0x55B0};
    inline constexpr EBML::Identifier MatrixCoefficients{0x55B1};
    inline constexpr EBML::Identifier BitsPerChannel{0x55B2};
    inline constexpr EBML::Identifier Projection{0x7670};
    inline constexpr EBML::Identifier ProjectionType{0x7671};
} // namespace Amaranth::Matroska::ids
