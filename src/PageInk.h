/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

struct InkStyle {
    static constexpr Color colors[] = {RGB(230, 80, 54),  RGB(44, 114, 230), RGB(33, 160, 85),
                                       RGB(255, 213, 53), RGB(24, 24, 24),   RGB(255, 255, 255)};
    static constexpr float widths[] = {0.0025f, 0.005f, 0.010f};
    u8 colorIndex = 0;
    u8 widthIndex = 1;

    Color PenColor() const { return colors[colorIndex]; }
    float Width(SizeF size) const { return std::min(size.dx, size.dy) * widths[widthIndex]; }
};

struct InkPoint {
    PointF position;
    bool startsStroke;
    InkStyle style;
};

struct PageInk {
    Vec<InkPoint> points;
    InkStyle pen;

    static constexpr int historyLimit = 16;
    Vec<InkPoint> history[historyLimit];
    int cursor = 0;
    int used = 0;

    static void SwapPoints(Vec<InkPoint>& a, Vec<InkPoint>& b) {
        std::swap(a.els, b.els);
        std::swap(a.len, b.len);
        std::swap(a.cap, b.cap);
    }

    void Remember(Vec<InkPoint>& before) {
        for (int i = cursor; i < used; i++) VecReset(history[i]);
        if (cursor == historyLimit) {
            for (int i = 1; i < historyLimit; i++) SwapPoints(history[i - 1], history[i]);
            cursor--;
        }
        SwapPoints(history[cursor++], before);
        used = cursor;
    }

    void Undo() {
        if (cursor > 0) SwapPoints(points, history[--cursor]);
    }
    void Redo() {
        if (cursor < used) SwapPoints(points, history[cursor++]);
    }

    int StrokeEnd(int start) const {
        int i = start + 1;
        while (i < len(points) && !points[i].startsStroke) i++;
        return i;
    }
    PointF At(int i, SizeF size) const {
        PointF p = points[i].position;
        return {p.x * size.dx, p.y * size.dy};
    }
};
