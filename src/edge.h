// Edge geometry: which side of the screen the dock sits on, and rectangle maths that works for all four.
// Two directions are enough to describe everything the dock does:
//   along   the way the icons run: down the screen on the left and right edges, across it on the top and bottom
//   depth   from the dock's own screen edge towards the middle of the screen
// Code that places or draws something asks these helpers, so no side is a special case anywhere else.
#pragma once
#include <windows.h>

enum class Edge { Right, Left, Top, Bottom };
static const wchar_t* const kEdgeNames[] = { L"Right", L"Left", L"Top", L"Bottom" };   // menu and settings file

inline bool IsColumn(Edge e) { return e == Edge::Right || e == Edge::Left; }
inline Edge Opposite(Edge e) {
    switch (e) {
    case Edge::Right: return Edge::Left;
    case Edge::Left: return Edge::Right;
    case Edge::Top: return Edge::Bottom;
    default: return Edge::Top;
    }
}
// +1 when moving towards this edge makes the coordinate bigger
inline int OutSign(Edge e) { return e == Edge::Right || e == Edge::Bottom ? 1 : -1; }

inline LONG& Side(RECT& r, Edge e) {
    switch (e) {
    case Edge::Right: return r.right;
    case Edge::Left: return r.left;
    case Edge::Top: return r.top;
    default: return r.bottom;
    }
}
inline LONG Side(const RECT& r, Edge e) { return Side(const_cast<RECT&>(r), e); }
// Moves one side outwards (or inwards when by < 0)
inline void Grow(RECT& r, Edge e, int by) { Side(r, e) += OutSign(e) * by; }
inline void GrowAlong(RECT& r, Edge e, int by) { if (IsColumn(e)) InflateRect(&r, 0, by); else InflateRect(&r, by, 0); }

inline int Width(const RECT& r) { return r.right - r.left; }
inline int Height(const RECT& r) { return r.bottom - r.top; }
inline int AlongStart(const RECT& r, Edge e) { return IsColumn(e) ? r.top : r.left; }
inline int AlongLength(const RECT& r, Edge e) { return IsColumn(e) ? Height(r) : Width(r); }

// How far side e of `inner` is from side e of `outer`, measured inwards
inline int DepthOf(const RECT& inner, const RECT& outer, Edge e) { return (Side(outer, e) - Side(inner, e)) * OutSign(e); }

// A box against edge e of `screen`: `inset` away from it, `depth` deep, and `length` long, centred along the edge
inline RECT BoxAtEdge(const RECT& screen, Edge e, int inset, int depth, int length) {
    RECT r = screen;
    Grow(r, e, -inset);
    Side(r, Opposite(e)) = Side(r, e) - OutSign(e) * depth;
    int from = AlongStart(screen, e) + (AlongLength(screen, e) - length) / 2;
    if (IsColumn(e)) { r.top = from; r.bottom = from + length; }
    else { r.left = from; r.right = from + length; }
    return r;
}
// A w x h box beside `anchor`, on the side facing away from edge e, centred on `mid` along the edge and kept
// `keep` inside `screen`
inline RECT BoxBeside(const RECT& anchor, Edge e, int gap, int w, int h, int mid, const RECT& screen, int keep) {
    Edge in = Opposite(e);
    LONG near_ = Side(anchor, in) + OutSign(in) * gap;
    LONG x, y;
    if (IsColumn(e)) { x = OutSign(in) > 0 ? near_ : near_ - w; y = mid - h / 2; }
    else { y = OutSign(in) > 0 ? near_ : near_ - h; x = mid - w / 2; }
    // the top left corner wins when the box is larger than the screen
    if (x + w > screen.right - keep) x = screen.right - keep - w;
    if (y + h > screen.bottom - keep) y = screen.bottom - keep - h;
    if (x < screen.left + keep) x = screen.left + keep;
    if (y < screen.top + keep) y = screen.top + keep;
    return { x, y, x + w, y + h };
}
