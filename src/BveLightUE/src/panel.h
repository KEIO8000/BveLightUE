// The needles of a vehicle's panel file that BVE moves by an ATS plugin's panel value, and which of them draw
// the vehicle's wiper (the rain on the glass is wiped where BVE draws their images: device.cpp,
// setUpVehicleWiper; docs/WIPER_RESEARCH.md). Text only: reading the files is scenario.cpp's (readVehiclePanel).
//
// Both panel formats (BveTs Instrument Panel 2.xx and the older panel2.cfg) have the same sections and keys.
// A comment starts at ';', '//' or '#', except a '#' that begins a colour (TransparentColor = #0000FF). A
// section written as a comment ("#[Needle]") is not one: its commented "Key = value" lines are its own, not
// comments of the next section. Comment lines above a section header (blank lines between or not) belong to
// that section; a comment on the header line, or on or between the lines of a section, to that section.
#pragma once
#include <string>
#include <vector>

namespace bl {

struct PanelNeedle {
    int index = -1;               // N of "Subject = atsN" (0..255)
    int line = 0;                 // of its [Needle] header, from 1
    // the needle's range and spring as written (BVE moves the needle by them: the DLL reads none of it; the panel
    // survey tool, test/panelscan.cpp, writes them out)
    double minimum = 0, maximum = 0, naturalFreq = 0, dampingRatio = 0;
    bool hasMinimum = false, hasMaximum = false, hasNaturalFreq = false, hasDampingRatio = false;
    std::wstring daytimeImage, nighttimeImage;  // as written
    std::wstring comment;         // the comments that belong to it, joined with " | "
    std::string named;            // why it draws the wiper ("image wiperL.png", "comment ..."); empty: not named so
};

// The panel file's [This]: the numbers the rain on the glass places the panel with (docs/GLASS_RAIN_DESIGN.md 2.2;
// the last [This] counts; its image is a section like the others: parsePanelSections): Resolution = panel pixels
// across the screen's width at zoom 1, Center = the panel pixel at the screen's centre in the default view (both
// checked against BVE's own matrices of the panel's draws, 12/10), and the range Left, Top, Right, Bottom (panel
// pixels). placed: Resolution above 0 and Center given (else none of it is used: BVE's format page gives no default
// for them); ranged[0]: Left and Right given, Right above Left; ranged[1]: Top and Bottom given, Bottom above Top.
struct PanelThis {
    bool found = false;
    bool placed = false, ranged[2] = {};
    double resolution = 0, center[2] = {}, left = 0, top = 0, right = 0, bottom = 0;
};
PanelThis parsePanelThis(const std::wstring& text);

// Every section of a panel file with what the rain on the glass takes the frame's place of the panel from
// (docs/GLASS_RAIN_DESIGN.md 2.2; device.cpp, setUpGlassPanel) - its type (lower case), header line (the log),
// images and Location as written.
struct PanelSection {
    std::wstring type;
    int line = 0;
    std::wstring daytimeImage, nighttimeImage, location;
};
std::vector<PanelSection> parsePanelSections(const std::wstring& text);

// The images whose draws tell where the panel lies on the screen in a frame (docs/GLASS_RAIN_DESIGN.md 2.2; the
// renderer's reference images): those of [PilotLamp] and [DigitalNumber] sections at their Location and [This]'s
// image at panel pixel (0, 0), each only when it is the image of no other section of the file (an image two
// sections share is drawn at two places: its draw cannot say which; a section naming one file as both its images
// counts once). Needles never, nor other section types: their drawing was not measured. None at all when [This] is
// not placed: BVE's format page gives no default for Resolution and Center, so the panel's pixels - the unit of
// every Location - are not known. path: an image as written -> its file in one form (empty: none).
struct PanelPlaceImage {
    std::wstring path, written, type;  // the file, the image as written, the section's type
    int line = 0;                      // the section's header line
    double x = 0, y = 0;               // its Location, panel pixels
};
struct PanelPlaceImages {
    std::vector<PanelPlaceImage> images;
    int shared = 0;    // images left out as the image of more than one section
    int unplaced = 0;  // lamp sections without a Location
};
PanelPlaceImages panelPlaceImages(const PanelThis& t, const std::vector<PanelSection>& sections, std::wstring (*path)(const void* ctx, const std::wstring& written),
                                  const void* ctx);

// "x, y" (blanks around either number allowed, as panel files write Location and Center) -> two finite numbers.
// False: not two numbers.
bool parsePanelPair(const std::wstring& text, double* x, double* y);

// "text; comment" -> text and comment, both trimmed (comment empty when there is none)
void splitComment(const std::wstring& line, std::wstring* code, std::wstring* comment);

// Every [Needle] of a panel file's text whose Subject is atsN, in the file's order, with `named` filled in: a
// needle is named the wiper when the file name of one of its images (without its folder) contains "wip",
// "ワイパ", "ﾜｲﾊﾟ" or "窓拭", or its comment contains "wiper", "ワイパ", "ﾜｲﾊﾟ" or "窓拭" (any case). These are the
// words of the survey of 1,446 vehicles that found 279 of 298 wiper needles and nothing else.
std::vector<PanelNeedle> parsePanelNeedles(const std::wstring& text);

// The wiper's panel index chosen from a panel's needles. The panel's wiper indices are those of its named
// needles; every needle with such an index counts as a wiper needle. Of several indices: the one a known
// wiper plugin of the vehicle names (`hinted`), then the one with the most needles, then the lowest.
struct WiperChoice {
    int index = -1;               // -1: the panel has no wiper needle
    std::vector<int> candidates;  // its wiper indices, ascending
    std::string why;              // how the index was chosen, for the log
};
WiperChoice chooseWiperIndex(const std::vector<PanelNeedle>& needles, const std::vector<int>& hinted);

}  // namespace bl
