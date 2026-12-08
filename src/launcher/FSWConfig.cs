// FSWConfig.exe - settings launcher for the Full Spectrum Warrior fix.
// Edits only the files the game and the fix already read: Resolution.cfg, Language.cfg,
// KeyMap.txt (backed up once to KeyMap.txt.bak) and fsw_fix.ini (written from the embedded
// default when missing). "Play" saves and starts the game; as a Steam launch option
// ("<path>\FSWConfig.exe" %command%) it starts the command Steam passes.
// C# 5 (the compiler shipped with .NET Framework 4.x): no string interpolation, no ?. operator.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows.Forms;

static class L {
    // The interface is English only; the Italian texts are kept but not used.
    public static string T(string en, string it) { return en; }
}

// Look of the game's menus (Shell.pak): satellite map with a grid behind a pale glowing frame,
// a yellow ruler on top and a dashed line at the bottom; dark red bars with a lighter red edge for
// buttons, "< value >" selectors and ruler sliders; the title bar has a gold glow; white small
// caps labels, grey 170,170,170 values (Copperplate Gothic in the game: Verdana when missing).
static class Theme {
    public static readonly Color Red = Color.FromArgb(104, 20, 14);
    public static readonly Color RedHover = Color.FromArgb(128, 28, 18);
    public static readonly Color RedEdge = Color.FromArgb(178, 50, 32);
    public static readonly Color RedOff = Color.FromArgb(62, 24, 18);
    public static readonly Color Gold = Color.FromArgb(236, 196, 52);
    public static readonly Color Frame = Color.FromArgb(226, 228, 170);
    public static readonly Color Ruler = Color.FromArgb(206, 176, 64);
    public static readonly Color Text = Color.FromArgb(170, 170, 170);
    public static readonly Color Bright = Color.FromArgb(255, 255, 255);
    public static readonly Color Dim = Color.FromArgb(112, 108, 96);
    public static readonly Color Note = Color.FromArgb(160, 156, 132);
    public static readonly Color GridBack = Color.FromArgb(30, 30, 22);
    public static readonly Color Cell = Color.FromArgb(46, 20, 14);
    public static readonly Color Dup = Color.FromArgb(150, 40, 20);

    static readonly HashSet<string> Families = new HashSet<string>(
        new System.Drawing.Text.InstalledFontCollection().Families.Select(f => f.Name), StringComparer.OrdinalIgnoreCase);
    static string Pick(params string[] names) {
        foreach (var n in names) if (Families.Contains(n)) return n;
        return "Verdana";
    }
    public static readonly string Face = Pick("Copperplate Gothic Light", "Copperplate Gothic Bold", "Verdana", "Tahoma");
    public static Font F(float size) { return new Font(Face, size); }

    public static float Scale = 1f;  // DPI / 96, set by the form
    public static int S(int v) { return (int)Math.Round(v * Scale); }

    static readonly Graphics Measurer = Graphics.FromImage(new Bitmap(1, 1));

    // Small caps: the first letter of each word at full size, the rest in capitals at 78 %,
    // on one baseline. Shrinks to fit the width.
    public static void Caps(Graphics g, string text, Rectangle r, Color c, float size, bool center) {
        if (string.IsNullOrEmpty(text)) return;
        float w = CapsWidth(g, text, size);
        if (w > r.Width && w > 0) { size *= r.Width / w; w = CapsWidth(g, text, size); }
        g.TextRenderingHint = System.Drawing.Text.TextRenderingHint.AntiAliasGridFit;
        using (var big = F(size))
        using (var small = F(size * 0.78f))
        using (var br = new SolidBrush(c)) {
            float emPx = big.SizeInPoints * g.DpiY / 72f;
            var fam = big.FontFamily;
            float asc = emPx * fam.GetCellAscent(FontStyle.Regular) / fam.GetEmHeight(FontStyle.Regular);
            float ascSmall = asc * 0.78f;
            float capH = asc * 0.72f;  // about the capital height inside the ascent
            float baseline = r.Y + (r.Height + capH) / 2f;
            float x = center ? r.X + (r.Width - w) / 2f : r.X;
            foreach (var run in Runs(text)) {
                var f = run.Value ? big : small;
                g.DrawString(run.Key, f, br, x, baseline - (run.Value ? asc : ascSmall), StringFormat.GenericTypographic);
                x += RunWidth(g, run.Key, f);
            }
        }
    }
    public static float CapsWidth(Graphics g, string text, float size) {
        float w = 0;
        using (var big = F(size))
        using (var small = F(size * 0.78f))
            foreach (var run in Runs(text)) w += RunWidth(g, run.Key, run.Value ? big : small);
        return w;
    }
    public static int CapsWidth(string text, float size) { return (int)Math.Ceiling(CapsWidth(Measurer, text, size)); }
    static float RunWidth(Graphics g, string s, Font f) {
        var sf = (StringFormat)StringFormat.GenericTypographic.Clone();
        sf.FormatFlags |= StringFormatFlags.MeasureTrailingSpaces;
        return g.MeasureString(s, f, int.MaxValue, sf).Width;
    }
    // runs of (text, isBig)
    static List<KeyValuePair<string, bool>> Runs(string text) {
        var res = new List<KeyValuePair<string, bool>>();
        var sb = new StringBuilder();
        bool cur = true, wordStart = true, acronym = false;
        for (int i = 0; i < text.Length; i++) {
            char ch = text[i];
            if (wordStart && char.IsLetter(ch)) {  // a word written in capitals (EAX, MSAA) stays at full size
                int j = i;
                while (j < text.Length && char.IsLetterOrDigit(text[j])) j++;
                string word = text.Substring(i, j - i);
                acronym = word.Length > 1 && word == word.ToUpperInvariant();
            }
            bool big = (wordStart && char.IsLetter(ch)) || acronym || char.IsDigit(ch) || (!char.IsLetter(ch) && ch != ' ');
            if (ch == ' ') big = cur;  // a space keeps the size of the run it is in
            if (sb.Length > 0 && big != cur) { res.Add(new KeyValuePair<string, bool>(sb.ToString(), cur)); sb.Length = 0; }
            cur = big;
            sb.Append(char.ToUpperInvariant(ch));
            wordStart = !char.IsLetterOrDigit(ch);
            if (wordStart) acronym = false;
        }
        if (sb.Length > 0) res.Add(new KeyValuePair<string, bool>(sb.ToString(), cur));
        return res;
    }

    // the menus' bar: corners cut at 45 degrees
    public static GraphicsPath Bar(RectangleF r, float cut) {
        var p = new GraphicsPath();
        p.AddPolygon(new[] {
            new PointF(r.Left + cut, r.Top), new PointF(r.Right - cut, r.Top), new PointF(r.Right, r.Top + cut),
            new PointF(r.Right, r.Bottom - cut), new PointF(r.Right - cut, r.Bottom), new PointF(r.Left + cut, r.Bottom),
            new PointF(r.Left, r.Bottom - cut), new PointF(r.Left, r.Top + cut) });
        return p;
    }
    public static void DrawBar(Graphics g, Rectangle bounds, Color fill, Color edge, float edgeWidth) {
        g.SmoothingMode = SmoothingMode.AntiAlias;
        var r = new RectangleF(bounds.X + edgeWidth, bounds.Y + edgeWidth, bounds.Width - 2 * edgeWidth - 1, bounds.Height - 2 * edgeWidth - 1);
        using (var path = Bar(r, Math.Min(r.Height / 4f, S(10))))
        using (var br = new SolidBrush(fill))
        using (var pen = new Pen(edge, edgeWidth)) {
            g.FillPath(br, path);
            g.DrawPath(pen, path);
        }
    }
    public static void Arrow(Graphics g, RectangleF r, bool left, Color c) {
        float h = r.Height * 0.62f, w = h * 0.55f;
        float cx = r.X + r.Width / 2f, cy = r.Y + r.Height / 2f;
        var pts = left
            ? new[] { new PointF(cx - w / 2, cy), new PointF(cx + w / 2, cy - h / 2), new PointF(cx + w / 2, cy + h / 2) }
            : new[] { new PointF(cx + w / 2, cy), new PointF(cx - w / 2, cy - h / 2), new PointF(cx - w / 2, cy + h / 2) };
        g.SmoothingMode = SmoothingMode.AntiAlias;
        using (var br = new SolidBrush(c)) g.FillPolygon(br, pts);
    }

    // ---- the background: map-like terrain, grid, ruler, dashed line, glowing frame
    public static Bitmap Background(Size size, Rectangle frame) {
        int W = size.Width, H = size.Height;
        var rnd = new Random(1979);
        var val = new float[W * H];
        // value noise, four octaves
        int[] cells = { S(190), S(70), S(24), S(7) };
        float[] amps = { 0.45f, 0.28f, 0.17f, 0.10f };
        for (int o = 0; o < cells.Length; o++) {
            int cs = Math.Max(2, cells[o]);
            int gw = W / cs + 2, gh = H / cs + 2;
            var gv = new float[gw * gh];
            for (int i = 0; i < gv.Length; i++) gv[i] = (float)rnd.NextDouble();
            for (int y = 0; y < H; y++) {
                float fy = (float)y / cs; int y0 = (int)fy; float ty = fy - y0; ty = ty * ty * (3 - 2 * ty);
                for (int x = 0; x < W; x++) {
                    float fx = (float)x / cs; int x0 = (int)fx; float tx = fx - x0; tx = tx * tx * (3 - 2 * tx);
                    float a = gv[y0 * gw + x0], b = gv[y0 * gw + x0 + 1], c = gv[(y0 + 1) * gw + x0], d = gv[(y0 + 1) * gw + x0 + 1];
                    val[y * W + x] += amps[o] * ((a + (b - a) * tx) + ((c + (d - c) * tx) - (a + (b - a) * tx)) * ty);
                }
            }
        }
        var bmp = new Bitmap(W, H, PixelFormat.Format32bppArgb);
        var bd = bmp.LockBits(new Rectangle(0, 0, W, H), ImageLockMode.WriteOnly, PixelFormat.Format32bppArgb);
        var px = new int[W * H];
        for (int i = 0; i < px.Length; i++) {
            int x = i % W, y = i / W;
            float v = Math.Max(0, Math.Min(1, (val[i] - 0.25f) * 1.6f));
            int r = (int)(62 + 78 * v), g = (int)(60 + 70 * v), b = (int)(42 + 50 * v);
            float k = frame.Contains(x, y) ? 0.46f : 0.86f;  // the panel is dark, the map around it lighter
            px[i] = (255 << 24) | ((int)(r * k) << 16) | ((int)(g * k) << 8) | (int)(b * k);
        }
        Marshal.Copy(px, 0, bd.Scan0, px.Length);
        bmp.UnlockBits(bd);

        using (var g = Graphics.FromImage(bmp)) {
            g.SmoothingMode = SmoothingMode.AntiAlias;
            // roads: a few long faint curves, as on the map
            using (var road = new Pen(Color.FromArgb(46, 220, 210, 170), S(3)))
            using (var road2 = new Pen(Color.FromArgb(70, 20, 18, 10), S(2))) {
                g.DrawEllipse(road, W * 0.38f, H * 0.18f, W * 0.62f, H * 0.78f);
                g.DrawEllipse(road2, W * 0.40f, H * 0.21f, W * 0.58f, H * 0.72f);
                g.DrawBezier(road, -20, H * 0.62f, W * 0.25f, H * 0.40f, W * 0.45f, H * 0.95f, W + 20, H * 0.70f);
                g.DrawBezier(road2, W * 0.15f, -10, W * 0.22f, H * 0.4f, W * 0.05f, H * 0.7f, W * 0.18f, H + 10);
            }
            // map grid
            using (var gp = new Pen(Color.FromArgb(120, 14, 14, 8), S(2))) {
                for (int x = S(40); x < W; x += S(200)) g.DrawLine(gp, x, 0, x, H);
                for (int y = S(14); y < H; y += S(200)) g.DrawLine(gp, 0, y, W, y);
            }
            // ruler along the top
            int ry = S(30);
            using (var pen = new Pen(Theme.Ruler, Math.Max(1, S(2))))
            using (var thin = new Pen(Theme.Ruler, 1))
            using (var font = new Font("Consolas", 11f, FontStyle.Bold))
            using (var br = new SolidBrush(Theme.Ruler)) {
                g.DrawLine(pen, 0, ry, W, ry);
                int step = S(10), zero = W / 2;
                for (int i = -W; i <= W; i++) {
                    int x = zero + i * step;
                    if (x < 0 || x > W) continue;
                    int len = i % 10 == 0 ? S(22) : i % 5 == 0 ? S(14) : S(9);
                    g.DrawLine(i % 10 == 0 ? pen : thin, x, ry, x, ry + len);
                    if (i % 10 == 0) {
                        string n = Math.Abs(i).ToString(CultureInfo.InvariantCulture);
                        var sz = g.MeasureString(n, font);
                        g.DrawString(n, font, br, x - sz.Width / 2, ry + S(22));
                    }
                }
            }
            // dashed line along the bottom
            using (var dash = new Pen(Theme.Ruler, Math.Max(1, S(2)))) {
                dash.DashPattern = new[] { 6f, 4f };
                int y = H - S(22);
                g.DrawLine(dash, 0, y, W, y);
            }
            // pale frame with a glow
            for (int i = 6; i >= 1; i--)
                using (var glow = new Pen(Color.FromArgb(12 * (7 - i), Theme.Frame), S(2) * i + S(3)))
                    g.DrawRectangle(glow, frame);
            using (var fp = new Pen(Theme.Frame, Math.Max(2, S(3)))) g.DrawRectangle(fp, frame);
        }
        return bmp;
    }

    public static void Grid(DataGridView g) {
        g.BackgroundColor = GridBack;
        g.BorderStyle = BorderStyle.None;
        g.GridColor = Color.FromArgb(96, 34, 22);
        g.CellBorderStyle = DataGridViewCellBorderStyle.SingleHorizontal;
        g.EnableHeadersVisualStyles = false;
        g.ColumnHeadersBorderStyle = DataGridViewHeaderBorderStyle.None;
        g.ColumnHeadersHeightSizeMode = DataGridViewColumnHeadersHeightSizeMode.DisableResizing;
        g.ColumnHeadersHeight = S(28);
        var h = g.ColumnHeadersDefaultCellStyle;
        h.BackColor = Red; h.ForeColor = Bright; h.SelectionBackColor = Red; h.SelectionForeColor = Bright;
        h.Font = F(9.5f);
        h.Padding = new Padding(S(6), 0, 0, 0);
        var d = g.DefaultCellStyle;
        d.BackColor = Cell; d.ForeColor = Text; d.SelectionBackColor = RedEdge; d.SelectionForeColor = Bright;
        d.Font = F(9f);
        g.RowTemplate.Height = S(22);
        g.EditingControlShowing += delegate(object s, DataGridViewEditingControlShowingEventArgs e) {
            e.Control.BackColor = Cell;
            e.Control.ForeColor = Bright;
        };
    }
}

// Base of the painted controls: transparent over the form's background, double buffered.
class Painted : Control {
    protected bool hover;
    public Painted() {
        SetStyle(ControlStyles.SupportsTransparentBackColor | ControlStyles.OptimizedDoubleBuffer | ControlStyles.AllPaintingInWmPaint |
                 ControlStyles.UserPaint | ControlStyles.ResizeRedraw, true);
        BackColor = Color.Transparent;
        Font = Theme.F(10f);
    }
    protected override void OnMouseEnter(EventArgs e) { hover = true; Invalidate(); base.OnMouseEnter(e); }
    protected override void OnMouseLeave(EventArgs e) { hover = false; Invalidate(); base.OnMouseLeave(e); }
    protected override void OnEnabledChanged(EventArgs e) { Invalidate(); base.OnEnabledChanged(e); }
    protected override void OnGotFocus(EventArgs e) { Invalidate(); base.OnGotFocus(e); }
    protected override void OnLostFocus(EventArgs e) { Invalidate(); base.OnLostFocus(e); }
}

// White small caps label (the menus' row names).
class CapsLabel : Painted {
    readonly float size;
    public Color Color = Theme.Bright;
    public bool Center = false;
    public CapsLabel(string text, float size) {
        this.size = size;
        Text = text;
        SetStyle(ControlStyles.Selectable, false);
        Size = new Size(Theme.CapsWidth(text, size) + Theme.S(6), Theme.S(30));
    }
    protected override void OnPaint(PaintEventArgs e) {
        Theme.Caps(e.Graphics, Text, ClientRectangle, Enabled ? Color : Theme.Dim, size, Center);
    }
}

// Red bar button, grey text that turns white with a gold edge under the mouse.
class RedButton : Painted, IButtonControl {
    public DialogResult DialogResult { get; set; }
    bool isDefault;
    public void NotifyDefault(bool value) { isDefault = value; Invalidate(); }
    public void PerformClick() { if (Enabled) OnClick(EventArgs.Empty); }
    public RedButton(string text) {
        Text = text;
        Size = new Size(Theme.S(220), Theme.S(44));
        Cursor = Cursors.Hand;
        TabStop = true;
    }
    protected override void OnKeyUp(KeyEventArgs e) {
        if (e.KeyCode == Keys.Space || e.KeyCode == Keys.Enter) PerformClick();
        base.OnKeyUp(e);
    }
    protected override void OnPaint(PaintEventArgs e) {
        bool hot = Enabled && (hover || Focused);
        Theme.DrawBar(e.Graphics, ClientRectangle, !Enabled ? Theme.RedOff : hot ? Theme.RedHover : Theme.Red,
                      hot ? Theme.Gold : Theme.RedEdge, Theme.S(2));
        Theme.Caps(e.Graphics, Text, Rectangle.Inflate(ClientRectangle, -Theme.S(14), 0),
                   !Enabled ? Theme.Dim : hot || isDefault ? Theme.Bright : Theme.Text, 11f, true);
    }
}

// "< value >" selector: the arrows (or the wheel, or Left/Right) step through the items.
class Selector : Painted {
    public readonly List<string> Items = new List<string>();
    int index = -1;
    public event EventHandler SelectedIndexChanged;
    public bool Wrap = true;
    public Selector() {
        Size = new Size(Theme.S(380), Theme.S(40));
        Cursor = Cursors.Hand;
        TabStop = true;
    }
    public int SelectedIndex {
        get { return index; }
        set {
            int v = Items.Count == 0 ? -1 : Math.Max(-1, Math.Min(Items.Count - 1, value));
            if (v == index) return;
            index = v;
            Invalidate();
            OnSelectedIndexChanged();
        }
    }
    public object SelectedItem {
        get { return index >= 0 && index < Items.Count ? Items[index] : null; }
        set { SelectedIndex = value == null ? -1 : Items.IndexOf(value as string); }
    }
    protected virtual void OnSelectedIndexChanged() { if (SelectedIndexChanged != null) SelectedIndexChanged(this, EventArgs.Empty); }
    protected virtual string Display { get { return SelectedItem as string ?? ""; } }
    public void Step(int dir) {
        if (Items.Count == 0) return;
        int n = index + dir;
        if (n < 0) n = Wrap ? Items.Count - 1 : 0;
        if (n >= Items.Count) n = Wrap ? 0 : Items.Count - 1;
        SelectedIndex = n;
    }
    RectangleF ArrowBox(bool left) {
        float w = Height * 0.8f;
        return left ? new RectangleF(Theme.S(4), 0, w, Height) : new RectangleF(Width - w - Theme.S(4), 0, w, Height);
    }
    protected override void OnMouseDown(MouseEventArgs e) {
        Focus();
        if (e.Button == MouseButtons.Left) Step(e.X < Width / 2 ? -1 : 1);
        base.OnMouseDown(e);
    }
    protected override void OnMouseWheel(MouseEventArgs e) { Step(e.Delta > 0 ? -1 : 1); base.OnMouseWheel(e); }
    protected override bool IsInputKey(Keys k) { return k == Keys.Left || k == Keys.Right || base.IsInputKey(k); }
    protected override void OnKeyDown(KeyEventArgs e) {
        if (e.KeyCode == Keys.Left) Step(-1);
        if (e.KeyCode == Keys.Right) Step(1);
        base.OnKeyDown(e);
    }
    protected override void OnPaint(PaintEventArgs e) {
        bool hot = Enabled && (hover || Focused);
        Theme.DrawBar(e.Graphics, ClientRectangle, Enabled ? Theme.Red : Theme.RedOff, hot ? Theme.Gold : Theme.RedEdge, Theme.S(2));
        Color ac = Enabled ? Theme.Bright : Theme.Dim;
        Theme.Arrow(e.Graphics, ArrowBox(true), true, ac);
        Theme.Arrow(e.Graphics, ArrowBox(false), false, ac);
        int pad = (int)(Height * 0.9f);
        Theme.Caps(e.Graphics, Display, new Rectangle(pad, 0, Width - 2 * pad, Height), Enabled ? (hot ? Theme.Bright : Theme.Text) : Theme.Dim, 10.5f, true);
    }
}

// Off / On selector standing in for a check box.
class Toggle : Selector {
    public event EventHandler CheckedChanged;
    public Toggle() { Items.Add("Off"); Items.Add("On"); SelectedIndex = 0; }
    public bool Checked { get { return SelectedIndex == 1; } set { SelectedIndex = value ? 1 : 0; } }
    protected override void OnSelectedIndexChanged() {
        base.OnSelectedIndexChanged();
        if (CheckedChanged != null) CheckedChanged(this, EventArgs.Empty);
    }
}

// Number selector over a list of presets (0 shows as Off); another value from the ini is added.
class NumberSelector : Selector {
    readonly List<int> values = new List<int>();
    public NumberSelector(params int[] presets) {
        Wrap = false;
        foreach (var v in presets) Add(v);
        SelectedIndex = 0;
    }
    void Add(int v) {
        int i = values.BinarySearch(v);
        if (i >= 0) return;
        i = ~i;
        values.Insert(i, v);
        Items.Insert(i, v == 0 ? "Off" : v.ToString(CultureInfo.InvariantCulture));
    }
    public int Value {
        get { return SelectedIndex >= 0 ? values[SelectedIndex] : 0; }
        set { Add(value); SelectedIndex = values.IndexOf(value); Invalidate(); }
    }
}

// Ruler slider: a red bar with ticks above and below, a black middle line and red markers.
class RulerSlider : Painted {
    int min, max = 100, val;
    public int SmallChange = 5, LargeChange = 10;
    public int TickFrequency;
    public event EventHandler ValueChanged;
    public RulerSlider() {
        Size = new Size(Theme.S(380), Theme.S(36));
        Cursor = Cursors.Hand;
        TabStop = true;
    }
    public int Minimum { get { return min; } set { min = value; Value = val; Invalidate(); } }
    public int Maximum { get { return max; } set { max = value; Value = val; Invalidate(); } }
    public int Value {
        get { return val; }
        set {
            int v = Math.Max(min, Math.Min(max, value));
            if (v == val) return;
            val = v;
            Invalidate();
            if (ValueChanged != null) ValueChanged(this, EventArgs.Empty);
        }
    }
    float Inner0 { get { return Theme.S(8); } }
    float InnerW { get { return Width - 2 * Inner0; } }
    void SetFromX(int x) {
        float t = Math.Max(0, Math.Min(1, (x - Inner0) / InnerW));
        int v = min + (int)Math.Round(t * (max - min));
        if (SmallChange > 1) v = (int)Math.Round(v / (double)SmallChange) * SmallChange;
        Value = v;
    }
    protected override void OnMouseDown(MouseEventArgs e) { Focus(); if (e.Button == MouseButtons.Left) SetFromX(e.X); base.OnMouseDown(e); }
    protected override void OnMouseMove(MouseEventArgs e) { if (e.Button == MouseButtons.Left) SetFromX(e.X); base.OnMouseMove(e); }
    protected override void OnMouseWheel(MouseEventArgs e) { Value += e.Delta > 0 ? SmallChange : -SmallChange; base.OnMouseWheel(e); }
    protected override bool IsInputKey(Keys k) { return k == Keys.Left || k == Keys.Right || base.IsInputKey(k); }
    protected override void OnKeyDown(KeyEventArgs e) {
        if (e.KeyCode == Keys.Left) Value -= SmallChange;
        if (e.KeyCode == Keys.Right) Value += SmallChange;
        base.OnKeyDown(e);
    }
    protected override void OnPaint(PaintEventArgs e) {
        var g = e.Graphics;
        bool hot = Enabled && (hover || Focused);
        Theme.DrawBar(g, ClientRectangle, Enabled ? Theme.Red : Theme.RedOff, hot ? Theme.Gold : Theme.RedEdge, Theme.S(2));
        g.SmoothingMode = SmoothingMode.None;
        Color tick = Enabled ? Color.FromArgb(210, 60, 40) : Theme.Dim;
        float y0 = Theme.S(4), y1 = Height - Theme.S(4), mid = Height / 2f;
        using (var p = new Pen(tick, 1))
        using (var p2 = new Pen(tick, Math.Max(1, Theme.S(2)))) {
            int n = 40;
            for (int i = 0; i <= n; i++) {
                float x = Inner0 + InnerW * i / n;
                float len = i % 10 == 0 ? Height * 0.36f : i % 5 == 0 ? Height * 0.26f : Height * 0.16f;
                var pen = i % 10 == 0 ? p2 : p;
                g.DrawLine(pen, x, y0, x, y0 + len);
                g.DrawLine(pen, x, y1, x, y1 - len);
            }
        }
        using (var black = new Pen(Color.Black, Math.Max(2, Theme.S(3)))) g.DrawLine(black, Inner0, mid, Inner0 + InnerW, mid);
        float t = max > min ? (val - min) / (float)(max - min) : 0;
        float xv = Inner0 + InnerW * t, a = Theme.S(7);
        g.SmoothingMode = SmoothingMode.AntiAlias;
        using (var br = new SolidBrush(Enabled ? Color.FromArgb(230, 70, 50) : Theme.Dim)) {
            g.FillPolygon(br, new[] { new PointF(xv - a / 1.4f, mid - a * 1.5f), new PointF(xv + a / 1.4f, mid - a * 1.5f), new PointF(xv, mid - Theme.S(2)) });
            g.FillPolygon(br, new[] { new PointF(xv - a / 1.4f, mid + a * 1.5f), new PointF(xv + a / 1.4f, mid + a * 1.5f), new PointF(xv, mid + Theme.S(2)) });
        }
    }
}

// The title bar of a menu: red with a gold glow, white arrows that change the page.
class TitleBar : Painted {
    public event EventHandler Prev, Next;
    public TitleBar() { Size = new Size(Theme.S(560), Theme.S(54)); Cursor = Cursors.Hand; }
    protected override void OnMouseDown(MouseEventArgs e) {
        if (e.Button == MouseButtons.Left) {
            var h = e.X < Width / 2 ? Prev : Next;
            if (h != null) h(this, EventArgs.Empty);
        }
        base.OnMouseDown(e);
    }
    protected override void OnPaint(PaintEventArgs e) {
        var g = e.Graphics;
        int pad = Theme.S(6);
        var r = Rectangle.Inflate(ClientRectangle, -pad, -pad);
        for (int i = 4; i >= 1; i--)
            Theme.DrawBar(g, Rectangle.Inflate(r, i * Theme.S(1), i * Theme.S(1)), Color.Transparent, Color.FromArgb(40 * (5 - i), Theme.Gold), Theme.S(2));
        Theme.DrawBar(g, r, Theme.Red, Theme.Gold, Theme.S(3));
        float w = r.Height * 0.85f;
        Theme.Arrow(g, new RectangleF(r.X + Theme.S(8), r.Y, w, r.Height), true, Theme.Bright);
        Theme.Arrow(g, new RectangleF(r.Right - w - Theme.S(8), r.Y, w, r.Height), false, Theme.Bright);
        Theme.Caps(g, Text, r, Theme.Bright, 12f, true);
    }
}


static class Program {
    [DllImport("user32.dll")] static extern bool SetProcessDPIAware();

    [STAThread]
    static void Main(string[] args) {
        try { SetProcessDPIAware(); } catch { }
        using (var g = Graphics.FromHwnd(IntPtr.Zero)) Theme.Scale = g.DpiX / 96f;
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        string dir = FindGameDir(args);
        if (dir == null) return;
        Application.Run(new MainForm(dir, args));
    }

    static bool IsGameDir(string d) {
        return d != null && File.Exists(Path.Combine(d, "Launcher.exe")) && File.Exists(Path.Combine(d, "FSW.dll"));
    }

    static string FindGameDir(string[] args) {
        if (args.Length > 0) {
            try {
                string d = Path.GetDirectoryName(Path.GetFullPath(args[0]));
                if (IsGameDir(d)) return d;
            } catch { }
        }
        string self = AppDomain.CurrentDomain.BaseDirectory;
        if (IsGameDir(self)) return self;
        using (var fb = new FolderBrowserDialog()) {
            fb.Description = L.T("Select the Full Spectrum Warrior folder (the one with Launcher.exe)",
                                 "Seleziona la cartella di Full Spectrum Warrior (quella con Launcher.exe)");
            while (fb.ShowDialog() == DialogResult.OK) {
                if (IsGameDir(fb.SelectedPath)) return fb.SelectedPath;
                MessageBox.Show(L.T("Launcher.exe and FSW.dll are not in this folder.", "In questa cartella non ci sono Launcher.exe e FSW.dll."),
                                "FSW", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            }
        }
        return null;
    }
}

// fsw_fix.ini through the Windows profile API, so comments and unknown keys are kept.
class Ini {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    static extern int GetPrivateProfileString(string sec, string key, string def, StringBuilder ret, int size, string file);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    static extern bool WritePrivateProfileString(string sec, string key, string val, string file);

    readonly string path;
    public Ini(string path) { this.path = path; }

    public string Get(string sec, string key, string def) {
        var sb = new StringBuilder(512);
        GetPrivateProfileString(sec, key, def, sb, sb.Capacity, path);
        string s = sb.ToString();
        int c = s.IndexOf(';');  // inline comments, as the proxies' readers ignore them
        if (c >= 0) s = s.Substring(0, c);
        return s.Trim();
    }
    public int GetInt(string sec, string key, int def) {
        int v;
        return int.TryParse(Get(sec, key, def.ToString(CultureInfo.InvariantCulture)), NumberStyles.Integer, CultureInfo.InvariantCulture, out v) ? v : def;
    }
    public double GetDouble(string sec, string key, double def) {
        double v;
        return double.TryParse(Get(sec, key, def.ToString(CultureInfo.InvariantCulture)), NumberStyles.Float, CultureInfo.InvariantCulture, out v) ? v : def;
    }
    public void Set(string sec, string key, string val) { WritePrivateProfileString(sec, key, val, path); }
    public void Remove(string sec, string key) { WritePrivateProfileString(sec, key, null, path); }  // options that no longer exist
    public void Set(string sec, string key, int val) { Set(sec, key, val.ToString(CultureInfo.InvariantCulture)); }
    public void Set(string sec, string key, double val) { Set(sec, key, val.ToString("0.0#", CultureInfo.InvariantCulture)); }
}

// KeyMap.txt: "COMMAND <keys...>" lines, ';' comments. The key names are FSW.DLL's own table.
class KeyMap {
    public static readonly string[] Keys = {
        "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12",
        "`", "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "-", "=", "BACKSPACE",
        "INSERT", "HOME", "PAGEUP", "TAB", "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "[", "]", "\\",
        "DEL", "END", "PAGEDOWN", "A", "S", "D", "F", "G", "H", "J", "K", "L", ";", "'", "ENTER",
        "LSHIFT", "Z", "X", "C", "V", "B", "N", "M", ",", ".", "/", "RSHIFT", "LCTRL", "SPACE", "RCTRL",
        "NUM/", "NUM*", "NUM-", "NUM7", "NUM8", "NUM9", "NUM+", "NUM4", "NUM5", "NUM6", "NUM1", "NUM2", "NUM3",
        "NUM0", "NUM.", "NUMENTER",
        "LMOUSE", "MMOUSE", "RMOUSE", "MOUSE3", "MOUSE4", "MOUSE5", "MOUSE6", "MOUSE7", "WHEELUP", "WHEELDOWN"
    };
    // remappable commands, with the shipped bindings
    public static readonly string[][] Commands = {
        new[] { "ACTION_BUTTON", "Action / fire", "Azione / fuoco", "LMOUSE RCTRL" },
        new[] { "CANCEL", "Cancel", "Annulla", "` X MOUSE3" },
        new[] { "MOVEMENT_CURSOR", "Movement cursor", "Cursore di movimento", "RMOUSE NUM0" },
        new[] { "SWITCH_TEAMS", "Switch fire team", "Cambia squadra", "MMOUSE TAB" },
        new[] { "SELECT_TL", "Select Team Leader", "Seleziona caposquadra", "W" },
        new[] { "SELECT_AR", "Select Automatic Rifleman", "Seleziona mitragliere", "A" },
        new[] { "SELECT_G", "Select Grenadier", "Seleziona granatiere", "S" },
        new[] { "SELECT_R", "Select Rifleman", "Seleziona fuciliere", "D" },
        new[] { "TAKE_COVER", "Take cover", "Al riparo", "SPACE MOUSE4" },
        new[] { "GPS", "GPS map", "Mappa GPS", "E" },
        new[] { "REPORTING", "Report", "Rapporto", "F1 Q" },
        new[] { "FACING", "Facing", "Orientamento", "F" },
        new[] { "FRAG_GRENADE", "Frag grenade", "Granata a frammentazione", "1" },
        new[] { "M4203_GRENADE", "M203 grenade", "Granata M203", "2" },
        new[] { "SMOKE_GRENADE", "Smoke grenade", "Fumogeno", "3" },
        new[] { "INDIRECT_FIRE", "Indirect fire", "Fuoco indiretto", "4" },
        new[] { "ZOOM", "Zoom (hold)", "Zoom (tieni premuto)", "LSHIFT" },
        new[] { "ZOOM_IN", "Zoom in", "Avvicina", "WHEELUP" },
        new[] { "ZOOM_OUT", "Zoom out", "Allontana", "WHEELDOWN" },
        new[] { "CHAT", "Chat", "Chat", "T / \\" },
    };
    public const int Slots = 3;

    readonly string path;
    List<string> lines = new List<string>();
    public Dictionary<string, List<string>> Map = new Dictionary<string, List<string>>();

    public KeyMap(string path) {
        this.path = path;
        if (File.Exists(path)) lines = File.ReadAllLines(path, Encoding.Default).ToList();
        foreach (var c in Commands) Map[c[0]] = new List<string>();
        foreach (var l in lines) {
            var t = Tokens(l);
            if (t.Length > 0 && Map.ContainsKey(t[0].ToUpperInvariant()))
                Map[t[0].ToUpperInvariant()] = t.Skip(1).Select(k => k.ToUpperInvariant()).ToList();
        }
    }

    static string[] Tokens(string l) {
        string s = l.Trim();
        if (s.Length == 0 || s[0] == ';') return new string[0];
        return s.Split(new[] { ' ', '\t' }, StringSplitOptions.RemoveEmptyEntries);
    }

    public void Save() {
        if (File.Exists(path) && !File.Exists(path + ".bak")) File.Copy(path, path + ".bak");
        var done = new HashSet<string>();
        var outl = new List<string>();
        foreach (var l in lines) {
            var t = Tokens(l);
            string cmd = t.Length > 0 ? t[0].ToUpperInvariant() : null;
            if (cmd != null && Map.ContainsKey(cmd)) {
                if (done.Add(cmd)) outl.Add(Format(cmd));  // a repeated command line is dropped
            } else outl.Add(l);
        }
        foreach (var c in Commands) if (!done.Contains(c[0])) outl.Add(Format(c[0]));
        File.WriteAllLines(path, outl, Encoding.Default);
    }

    string Format(string cmd) {
        string pad = cmd.Length < 8 ? "\t\t" : "\t";
        return cmd + pad + string.Join("\t", Map[cmd]);
    }
}

class MainForm : Form {
    readonly string dir;
    readonly string[] args;
    readonly Ini ini;
    readonly KeyMap keys;
    string resExtra = "0";

    // Video
    Selector cbRes = new Selector(), cbHeat = new Selector(), cbBloomRes = new Selector(), cbVSync = new Selector(), cbAniso = new Selector(), cbMsaa = new Selector();
    Toggle chWide = new Toggle(), chBorderless = new Toggle(), chFxaa = new Toggle(), chFlip = new Toggle();
    NumberSelector nuFps = new NumberSelector(0, 30, 60, 75, 90, 100, 120, 144, 165, 180, 200, 240, 300);
    RulerSlider tbSharpen = new RulerSlider(), tbFxaaSub = new RulerSlider(), tbBloom = new RulerSlider(), tbLod = new RulerSlider(), tbCam = new RulerSlider();
    Label lbSharpen = new Label(), lbFxaaSub = new Label(), lbBloom = new Label(), lbLod = new Label(), lbCam = new Label();
    // Audio
    Selector cbEngine = new Selector();
    Toggle chEax = new Toggle();
    RulerSlider tbReverb = new RulerSlider();
    Label lbReverb = new Label();
    // Controls
    DataGridView grid = new DataGridView();
    // General
    Selector cbLang = new Selector();
    Toggle chLog = new Toggle();

    static readonly int[] AnisoValues = { 0, 2, 4, 8, 16 };
    static readonly int[] MsaaValues = { 0, 2, 4, 8 };
    static readonly int[] VSyncValues = { -1, 0, 1 };
    static readonly string[][] Languages = {
        new[] { "1", "English", "Inglese" }, new[] { "2", "Japanese", "Giapponese" }, new[] { "3", "German", "Tedesco" },
        new[] { "4", "French", "Francese" }, new[] { "5", "Spanish", "Spagnolo" }, new[] { "6", "Italian", "Italiano" },
        new[] { "7", "Korean", "Coreano" },
    };

    Rectangle frame;
    Panel[] pages;
    int page;
    TitleBar title;

    public MainForm(string dir, string[] args) {
        this.dir = dir;
        this.args = args;
        string iniPath = Path.Combine(dir, "fsw_fix.ini");
        if (!File.Exists(iniPath)) WriteDefaultIni(iniPath);
        ini = new Ini(iniPath);
        keys = new KeyMap(Path.Combine(dir, "KeyMap.txt"));

        Text = L.T("Full Spectrum Warrior - fix settings", "Full Spectrum Warrior - impostazioni fix");
        try { Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch { }  // FSW.ico, built in
        AutoScaleMode = AutoScaleMode.None;  // sizes are scaled by hand (Theme.S)
        Font = Theme.F(9.5f);
        ForeColor = Theme.Text;
        BackColor = Color.Black;
        DoubleBuffered = true;
        FormBorderStyle = FormBorderStyle.FixedSingle;
        MaximizeBox = false;
        ClientSize = new Size(Theme.S(1060), Theme.S(1152));
        StartPosition = FormStartPosition.CenterScreen;

        // the frame of the menu, with the title bar on its top edge
        frame = new Rectangle(Theme.S(26), Theme.S(84), ClientSize.Width - Theme.S(52), ClientSize.Height - Theme.S(84) - Theme.S(44));
        BackgroundImage = Theme.Background(ClientSize, frame);
        BackgroundImageLayout = ImageLayout.None;

        title = new TitleBar();
        title.Location = new Point((ClientSize.Width - title.Width) / 2, frame.Top + Theme.S(22));
        title.Prev += delegate { ShowPage(page - 1); };
        title.Next += delegate { ShowPage(page + 1); };
        Controls.Add(title);

        // pages between the title bar and the buttons
        var content = new Rectangle(frame.Left + Theme.S(40), title.Bottom + Theme.S(22), frame.Width - Theme.S(80), 0);
        int buttonsTop = frame.Bottom - Theme.S(28) - Theme.S(44);
        content.Height = buttonsTop - Theme.S(18) - content.Top;
        pages = new[] { VideoPage(), AudioPage(), KeysPage(), GeneralPage() };
        foreach (var p in pages) {
            p.Bounds = content;
            Controls.Add(p);
        }

        var bClose = new RedButton(L.T("Close", "Chiudi"));
        var bSave = new RedButton(L.T("Save", "Salva"));
        var bPlay = new RedButton(L.T("Play", "Gioca"));
        bPlay.Click += delegate { if (SaveAll()) { Launch(); Close(); } };
        bSave.Click += delegate { if (SaveAll()) MessageBox.Show(this, L.T("Settings saved.", "Impostazioni salvate."), Text); };
        bClose.Click += delegate { Close(); };
        var bs = new[] { bClose, bSave, bPlay };
        int gap = Theme.S(28), total = bs.Sum(b => b.Width) + gap * (bs.Length - 1), x = (ClientSize.Width - total) / 2;
        foreach (var b in bs) {
            b.Location = new Point(x, buttonsTop);
            x += b.Width + gap;
            Controls.Add(b);
        }
        AcceptButton = bPlay;
        CancelButton = bClose;

        LoadAll();
        ShowPage(0);
    }

    void ShowPage(int i) {
        page = (i + pages.Length) % pages.Length;
        title.Text = pages[page].Text;
        title.Invalidate();
        SuspendLayout();
        for (int k = 0; k < pages.Length; k++) pages[k].Visible = k == page;
        ResumeLayout();
    }

    protected override CreateParams CreateParams {
        get { var cp = base.CreateParams; cp.ExStyle |= 0x02000000; return cp; }  // WS_EX_COMPOSITED: no flicker over the background
    }

    [DllImport("dwmapi.dll")] static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int value, int size);
    protected override void OnHandleCreated(EventArgs e) {
        base.OnHandleCreated(e);
        try {
            int on = 1;
            DwmSetWindowAttribute(Handle, 20, ref on, 4);  // DWMWA_USE_IMMERSIVE_DARK_MODE (Windows 10 20H1+)
            int caption = 0x0E1210;  // COLORREF of a dark olive
            DwmSetWindowAttribute(Handle, 35, ref caption, 4);  // DWMWA_CAPTION_COLOR (Windows 11)
        } catch { }
    }

    void WriteDefaultIni(string path) {
        using (var s = typeof(MainForm).Assembly.GetManifestResourceStream("fsw_fix.ini"))
        using (var f = File.Create(path)) {
            if (s != null) s.CopyTo(f);
        }
    }

    // ---- layout helpers
    static TableLayoutPanel Table() {
        var t = new TableLayoutPanel { Dock = DockStyle.Top, AutoSize = true, ColumnCount = 2, BackColor = Color.Transparent };
        t.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        t.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, Theme.S(400)));
        return t;
    }
    static void Row(TableLayoutPanel t, string label, Control c) {
        var l = new CapsLabel(label, 10.5f) { Anchor = AnchorStyles.Left, Margin = new Padding(0, Theme.S(4), 0, Theme.S(4)) };
        c.Anchor = AnchorStyles.Left;
        c.Margin = new Padding(0, Theme.S(4), 0, Theme.S(4));
        t.Controls.Add(l);
        t.Controls.Add(c);
    }
    static void Wide(TableLayoutPanel t, Control c) {
        c.Margin = new Padding(0, Theme.S(6), 0, Theme.S(4));
        t.Controls.Add(c);
        t.SetColumnSpan(c, 2);
    }
    static Control Slider(RulerSlider tb, Label lb, int max) {
        tb.Minimum = 0; tb.Maximum = max; tb.TickFrequency = max / 10; tb.SmallChange = 5; tb.LargeChange = 10;
        tb.Width = Theme.S(310);
        tb.Location = new Point(0, Theme.S(2));
        lb.AutoSize = false;
        lb.Bounds = new Rectangle(tb.Right + Theme.S(10), 0, Theme.S(70), tb.Height + Theme.S(4));
        lb.TextAlign = ContentAlignment.MiddleLeft;
        lb.BackColor = Color.Transparent;
        lb.ForeColor = Theme.Text;
        lb.Font = Theme.F(10f);
        var p = new Panel { Size = new Size(Theme.S(390), tb.Height + Theme.S(4)), BackColor = Color.Transparent };
        p.Controls.Add(tb);
        p.Controls.Add(lb);
        return p;
    }
    static Label Note(string text) {
        return new Label { Text = text, AutoSize = true, MaximumSize = new Size(Theme.S(880), 0), ForeColor = Theme.Note, BackColor = Color.Transparent, Font = Theme.F(8.5f) };
    }
    static void Items(Selector cb, params string[] items) {
        cb.Items.Clear();
        cb.Items.AddRange(items);
    }
    // a page: its Text is the title shown in the title bar
    static Panel Page(string title, Control content) {
        var p = new Panel { Text = title, BackColor = Color.Transparent, AutoScroll = true };
        p.Controls.Add(content);
        return p;
    }
    static string BloomText(int v) { return v == 0 ? "OFF" : v == 100 ? "GAME" : (v / 100.0).ToString("0.00", CultureInfo.InvariantCulture); }
    // LodBias slider: 0..200 = bias 0..-2.00 (sharper distant textures)
    static string LodText(int v) { return v == 0 ? "OFF" : (-v / 100.0).ToString("0.00", CultureInfo.InvariantCulture); }
    static RedButton Default(string text) { return new RedButton(text) { Width = Theme.S(380) }; }

    // ---- pages
    Panel VideoPage() {
        var t = Table();
        foreach (var m in DisplayModes()) cbRes.Items.Add(m);
        Row(t, L.T("Resolution", "Risoluzione"), cbRes);
        Row(t, L.T("Wide screen 3D proportions", "Proporzioni 3D schermi larghi"), chWide);
        Row(t, L.T("Camera distance", "Distanza telecamera"), Slider(tbCam, lbCam, 400));
        tbCam.Minimum = 200; tbCam.TickFrequency = 20; tbCam.SmallChange = 10; tbCam.LargeChange = 50;
        tbCam.ValueChanged += delegate { lbCam.Text = tbCam.Value == 200 ? "GAME" : (tbCam.Value / 100.0).ToString("0.00", CultureInfo.InvariantCulture); };
        Row(t, L.T("Borderless window", "Finestra senza bordi"), chBorderless);
        Row(t, L.T("Flip model (borderless, VRR)", "Flip model (senza bordi, VRR)"), chFlip);
        chBorderless.CheckedChanged += delegate { chFlip.Enabled = chBorderless.Checked; };
        Items(cbVSync, L.T("Game's choice", "Scelta del gioco"), "Off", "On");
        Row(t, L.T("Vertical sync", "Sincronia verticale"), cbVSync);
        Row(t, L.T("Frame rate limit", "Limite fps"), nuFps);
        Items(cbAniso, "Off", "2x", "4x", "8x", "16x");
        Row(t, L.T("Anisotropic filtering", "Filtro anisotropico"), cbAniso);
        Items(cbMsaa, "Off", "2x", "4x", "8x");
        Row(t, L.T("Anti-aliasing (MSAA)", "Antialiasing (MSAA)"), cbMsaa);
        Row(t, L.T("FXAA anti-aliasing", "Antialiasing FXAA"), chFxaa);
        Row(t, L.T("FXAA smoothing", "Morbidezza FXAA"), Slider(tbFxaaSub, lbFxaaSub, 100));
        Row(t, L.T("Sharpening", "Nitidezza"), Slider(tbSharpen, lbSharpen, 100));
        Row(t, L.T("Texture LOD bias", "Bias LOD texture"), Slider(tbLod, lbLod, 200));
        tbLod.ValueChanged += delegate { lbLod.Text = LodText(tbLod.Value); };
        Row(t, L.T("Bloom strength", "Intensita bloom"), Slider(tbBloom, lbBloom, 100));
        tbBloom.ValueChanged += delegate { lbBloom.Text = BloomText(tbBloom.Value); };
        Items(cbBloomRes, L.T("Game", "Gioco"), "2x", "3x");
        Row(t, L.T("Bloom resolution", "Risoluzione bloom"), cbBloomRes);
        Items(cbHeat, "Off", L.T("Game", "Gioco"), L.T("Sharp", "Nitida"));
        Row(t, L.T("Heat haze", "Distorsione calore"), cbHeat);
        tbSharpen.ValueChanged += delegate { lbSharpen.Text = tbSharpen.Value == 0 ? "OFF" : (tbSharpen.Value / 100.0).ToString("0.00", CultureInfo.InvariantCulture); };
        tbFxaaSub.ValueChanged += delegate { lbFxaaSub.Text = (tbFxaaSub.Value / 100.0).ToString("0.00", CultureInfo.InvariantCulture); };
        chFxaa.CheckedChanged += delegate { tbFxaaSub.Enabled = chFxaa.Checked; };
        var bOrig = Default(L.T("Default", "Predefiniti"));
        bOrig.Click += delegate {
            chWide.Checked = true; chBorderless.Checked = true; cbVSync.SelectedIndex = Math.Max(0, Array.IndexOf(VSyncValues, 1)); nuFps.Value = 0;
            cbAniso.SelectedIndex = Math.Max(0, Array.IndexOf(AnisoValues, 16)); cbMsaa.SelectedIndex = Math.Max(0, Array.IndexOf(MsaaValues, 4)); chFxaa.Checked = false; tbSharpen.Value = 20; tbBloom.Value = 100; cbHeat.SelectedIndex = 2; cbBloomRes.SelectedIndex = 2; chFlip.Checked = true; tbLod.Value = 200; tbCam.Value = 300;
        };
        Row(t, "", bOrig);
        return Page("Video", t);
    }

    Panel AudioPage() {
        var t = Table();
        Items(cbEngine, L.T("DirectSound (original)", "DirectSound (originale)"), L.T("XAudio2 (3D and EAX)", "XAudio2 (3D ed EAX)"));
        Row(t, L.T("Sound engine", "Motore audio"), cbEngine);
        Row(t, L.T("EAX environmental reverb", "Riverbero ambientale EAX"), chEax);
        Row(t, L.T("Reverb level", "Livello del riverbero"), Slider(tbReverb, lbReverb, 400));
        tbReverb.TickFrequency = 50;
        tbReverb.ValueChanged += delegate { lbReverb.Text = (tbReverb.Value / 100.0).ToString("0.00", CultureInfo.InvariantCulture); };
        cbEngine.SelectedIndexChanged += delegate { chEax.Enabled = cbEngine.SelectedIndex == 1; tbReverb.Enabled = cbEngine.SelectedIndex == 1 && chEax.Checked; };
        chEax.CheckedChanged += delegate { tbReverb.Enabled = cbEngine.SelectedIndex == 1 && chEax.Checked; };
        Wide(t, Note(L.T("XAudio2 brings back 3D sound and the EAX reverb. With EAX on, also turn on EAX in the game's audio options. 1.00 = the level the game asks for.",
                         "XAudio2 ripristina l'audio 3D e il riverbero EAX. Con EAX attivo, attiva EAX anche nelle opzioni audio del gioco. 1,00 = il livello chiesto dal gioco.")));
        var bOrig = Default(L.T("Default", "Predefiniti"));
        bOrig.Click += delegate { cbEngine.SelectedIndex = 1; chEax.Checked = true; tbReverb.Value = 100; };
        Row(t, "", bOrig);
        return Page("Audio", t);
    }

    Panel KeysPage() {
        var p = new Panel { BackColor = Color.Transparent, Dock = DockStyle.Fill };
        grid.Dock = DockStyle.Fill;
        grid.AllowUserToAddRows = false; grid.AllowUserToDeleteRows = false; grid.AllowUserToResizeRows = false;
        grid.AllowUserToResizeColumns = false;
        grid.RowHeadersVisible = false; grid.SelectionMode = DataGridViewSelectionMode.CellSelect;
        grid.EditMode = DataGridViewEditMode.EditOnEnter;
        grid.AutoSizeColumnsMode = DataGridViewAutoSizeColumnsMode.Fill;
        Theme.Grid(grid);
        grid.Columns.Add(new DataGridViewTextBoxColumn { HeaderText = L.T("COMMAND", "COMANDO"), ReadOnly = true, FillWeight = 170 });
        for (int i = 0; i < KeyMap.Slots; i++) {
            var c = new DataGridViewComboBoxColumn { HeaderText = L.T("KEY ", "TASTO ") + (i + 1), FillWeight = 80, FlatStyle = FlatStyle.Flat, DisplayStyle = DataGridViewComboBoxDisplayStyle.Nothing };
            c.Items.Add("");
            c.Items.AddRange(KeyMap.Keys);
            grid.Columns.Add(c);
        }
        foreach (var c in KeyMap.Commands) grid.Rows.Add(L.T(c[1], c[2]));
        grid.Columns[0].DefaultCellStyle.ForeColor = Theme.Bright;
        grid.CellValueChanged += delegate { MarkDuplicates(); };
        grid.CurrentCellDirtyStateChanged += delegate { if (grid.IsCurrentCellDirty) grid.CommitEdit(DataGridViewDataErrorContexts.Commit); };
        grid.DataError += delegate(object s, DataGridViewDataErrorEventArgs e) { e.ThrowException = false; };

        var bottom = new Panel { Dock = DockStyle.Bottom, Height = Theme.S(58), BackColor = Color.Transparent };
        var note = Note(L.T("The arrow keys move the camera and cannot be changed. A key can be used by one command only. KeyMap.txt is backed up to KeyMap.txt.bak the first time.",
                            "Le frecce muovono la telecamera e non si possono cambiare. Ogni tasto può servire un solo comando. La prima volta KeyMap.txt viene copiato in KeyMap.txt.bak."));
        var bOrig = Default(L.T("Default keys", "Tasti predefiniti"));
        bOrig.Width = Theme.S(300);
        bOrig.Location = new Point(0, Theme.S(12));
        note.MaximumSize = new Size(Theme.S(560), 0);
        note.Location = new Point(bOrig.Right + Theme.S(20), Theme.S(14));
        bOrig.Click += delegate {
            for (int r = 0; r < KeyMap.Commands.Length; r++) FillRow(r, KeyMap.Commands[r][3].Split(' ').ToList());
            MarkDuplicates();
        };
        bottom.Controls.Add(note);
        bottom.Controls.Add(bOrig);
        p.Controls.Add(grid);
        p.Controls.Add(bottom);
        var pg = new Panel { Text = L.T("Keys", "Tasti"), BackColor = Color.Transparent };
        pg.Controls.Add(p);
        return pg;
    }

    Panel GeneralPage() {
        var t = Table();
        foreach (var l in Languages) cbLang.Items.Add(L.T(l[1], l[2]));
        Row(t, L.T("Game language", "Lingua del gioco"), cbLang);
        Wide(t, Note(L.T("Text and lip sync; the voices are the same in every language.",
                         "Testi e labiale; le voci sono le stesse in tutte le lingue.")));
        Row(t, L.T("Log files", "File di log"), chLog);
        Wide(t, Note(L.T("The fix writes fsw_*.log next to the game. Game folder: ", "La fix scrive fsw_*.log accanto al gioco. Cartella del gioco: ") + dir));
        return Page(L.T("General", "Generale"), t);
    }


    // ---- load / save
    void LoadAll() {
        // resolution: "width height x" (x kept as is)
        int w = 0, h = 0;
        try {
            var p = File.ReadAllText(Path.Combine(dir, "Resolution.cfg")).Split(new[] { ' ', '\t', '\r', '\n' }, StringSplitOptions.RemoveEmptyEntries);
            if (p.Length >= 2) { int.TryParse(p[0], out w); int.TryParse(p[1], out h); }
            if (p.Length >= 3) resExtra = p[2];
        } catch { }
        string cur = w + " x " + h;
        if (w > 0 && !cbRes.Items.Contains(cur)) cbRes.Items.Add(cur);
        cbRes.SelectedItem = w > 0 ? cur : null;
        if (cbRes.SelectedIndex < 0 && cbRes.Items.Count > 0) cbRes.SelectedIndex = cbRes.Items.Count - 1;

        chWide.Checked = ini.GetInt("Graphics", "Widescreen", 1) != 0;
        chBorderless.Checked = ini.GetInt("Graphics", "Borderless", 1) != 0;
        cbVSync.SelectedIndex = Math.Max(0, Array.IndexOf(VSyncValues, ini.GetInt("Graphics", "VSync", 1)));
        nuFps.Value = Math.Max(0, Math.Min(1000, ini.GetInt("Graphics", "FrameLimit", 0)));
        cbAniso.SelectedIndex = Math.Max(0, Array.IndexOf(AnisoValues, ini.GetInt("Graphics", "Anisotropy", 16)));
        cbMsaa.SelectedIndex = Math.Max(0, Array.IndexOf(MsaaValues, ini.GetInt("Graphics", "MSAA", 4)));
        chFxaa.Checked = ini.GetInt("Graphics", "FXAA", 0) != 0;
        chFlip.Checked = ini.GetInt("Graphics", "FlipModel", 1) != 0;
        chFlip.Enabled = chBorderless.Checked;
        tbFxaaSub.Value = Clamp((int)Math.Round(ini.GetDouble("Graphics", "FXAASubpixel", 0.75) * 100), 0, 100);
        tbSharpen.Value = Clamp((int)Math.Round(ini.GetDouble("Graphics", "Sharpen", 0.2) * 100), 0, 100);
        tbBloom.Value = Clamp((int)Math.Round(ini.GetDouble("Graphics", "Bloom", 1) * 100), 0, 100);
        lbBloom.Text = BloomText(tbBloom.Value);
        tbLod.Value = Clamp((int)Math.Round(-ini.GetDouble("Graphics", "LodBias", -2.0) * 100), 0, 200);
        lbLod.Text = LodText(tbLod.Value);
        double cam = ini.GetDouble("Graphics", "CameraDistance", 3.0);
        tbCam.Value = Clamp((int)Math.Round((cam <= 0 ? 2.0 : cam) * 100), 200, 400);
        lbCam.Text = tbCam.Value == 200 ? "GAME" : (tbCam.Value / 100.0).ToString("0.00", CultureInfo.InvariantCulture);
        cbHeat.SelectedIndex = Clamp(ini.GetInt("Graphics", "HeatHaze", 2), 0, 2);
        cbBloomRes.SelectedIndex = Clamp(ini.GetInt("Graphics", "BloomResolution", 3), 1, 3) - 1;
        lbSharpen.Text = tbSharpen.Value == 0 ? "Off" : (tbSharpen.Value / 100.0).ToString("0.00", CultureInfo.InvariantCulture);
        lbFxaaSub.Text = (tbFxaaSub.Value / 100.0).ToString("0.00", CultureInfo.InvariantCulture);
        tbFxaaSub.Enabled = chFxaa.Checked;

        cbEngine.SelectedIndex = ini.GetInt("Audio", "Engine", 1) == 1 ? 1 : 0;
        chEax.Checked = ini.GetInt("Audio", "EAX", 1) != 0;
        tbReverb.Value = Clamp((int)Math.Round(ini.GetDouble("Audio", "ReverbGain", 1.0) * 100), 0, 400);
        lbReverb.Text = (tbReverb.Value / 100.0).ToString("0.00", CultureInfo.InvariantCulture);
        chEax.Enabled = cbEngine.SelectedIndex == 1;
        tbReverb.Enabled = cbEngine.SelectedIndex == 1 && chEax.Checked;

        for (int r = 0; r < KeyMap.Commands.Length; r++) FillRow(r, keys.Map[KeyMap.Commands[r][0]]);
        MarkDuplicates();

        int lang = 6;
        try { int.TryParse(File.ReadAllText(Path.Combine(dir, "Language.cfg")).Trim(), out lang); } catch { }
        cbLang.SelectedIndex = lang >= 1 && lang <= Languages.Length ? lang - 1 : 0;
        chLog.Checked = ini.GetInt("General", "Log", 0) != 0;
    }

    static int Clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

    void FillRow(int r, List<string> k) {
        for (int i = 0; i < KeyMap.Slots; i++) {
            string v = i < k.Count ? k[i].ToUpperInvariant() : "";
            grid.Rows[r].Cells[i + 1].Value = Array.IndexOf(KeyMap.Keys, v) >= 0 ? v : "";
        }
    }

    List<string> RowKeys(int r) {
        var k = new List<string>();
        for (int i = 0; i < KeyMap.Slots; i++) {
            string v = grid.Rows[r].Cells[i + 1].Value as string;
            if (!string.IsNullOrEmpty(v) && !k.Contains(v)) k.Add(v);
        }
        return k;
    }

    // returns the keys used by more than one command, and colours their cells
    HashSet<string> MarkDuplicates() {
        var count = new Dictionary<string, int>();
        for (int r = 0; r < grid.Rows.Count; r++)
            foreach (var k in RowKeys(r)) count[k] = (count.ContainsKey(k) ? count[k] : 0) + 1;
        var dup = new HashSet<string>(count.Where(kv => kv.Value > 1).Select(kv => kv.Key));
        for (int r = 0; r < grid.Rows.Count; r++)
            for (int i = 1; i <= KeyMap.Slots; i++) {
                string v = grid.Rows[r].Cells[i].Value as string;
                grid.Rows[r].Cells[i].Style.BackColor = v != null && dup.Contains(v) ? Theme.Dup : Theme.Cell;
            }
        return dup;
    }

    bool SaveAll() {
        grid.EndEdit();
        var dup = MarkDuplicates();
        if (dup.Count > 0) {
            MessageBox.Show(this, L.T("These keys are assigned to more than one command: ", "Questi tasti sono assegnati a più comandi: ") + string.Join(" ", dup),
                            Text, MessageBoxButtons.OK, MessageBoxIcon.Warning);
            return false;
        }
        var empty = new List<string>();
        for (int r = 0; r < KeyMap.Commands.Length; r++) if (RowKeys(r).Count == 0) empty.Add(L.T(KeyMap.Commands[r][1], KeyMap.Commands[r][2]));
        if (empty.Count > 0 && MessageBox.Show(this,
                L.T("These commands have no key and cannot be used in game: ", "Questi comandi non hanno tasti e non si potranno usare in gioco: ") +
                string.Join(", ", empty) + L.T(". Save anyway?", ". Salvare comunque?"),
                Text, MessageBoxButtons.YesNo, MessageBoxIcon.Warning) != DialogResult.Yes)
            return false;
        try {
            var res = cbRes.SelectedItem as string;
            if (res != null) {
                var p = res.Split('x');
                File.WriteAllText(Path.Combine(dir, "Resolution.cfg"), p[0].Trim() + " " + p[1].Trim() + " " + resExtra, Encoding.ASCII);
            }
            File.WriteAllText(Path.Combine(dir, "Language.cfg"), (cbLang.SelectedIndex + 1).ToString(CultureInfo.InvariantCulture) + "\r\n", Encoding.ASCII);

            ini.Set("Graphics", "Widescreen", chWide.Checked ? 1 : 0);
            ini.Set("Graphics", "Borderless", chBorderless.Checked ? 1 : 0);
            ini.Set("Graphics", "VSync", VSyncValues[Math.Max(0, cbVSync.SelectedIndex)]);
            ini.Set("Graphics", "FrameLimit", (int)nuFps.Value);
            ini.Set("Graphics", "Anisotropy", AnisoValues[Math.Max(0, cbAniso.SelectedIndex)]);
            ini.Set("Graphics", "MSAA", MsaaValues[Math.Max(0, cbMsaa.SelectedIndex)]);
            ini.Set("Graphics", "FXAA", chFxaa.Checked ? 1 : 0);
            ini.Remove("Graphics", "AlphaToCoverage");
            ini.Set("Graphics", "FlipModel", chFlip.Checked ? 1 : 0);
            ini.Set("Graphics", "FXAASubpixel", tbFxaaSub.Value / 100.0);
            ini.Set("Graphics", "Sharpen", tbSharpen.Value / 100.0);
            ini.Set("Graphics", "Bloom", tbBloom.Value / 100.0);
            ini.Set("Graphics", "LodBias", -tbLod.Value / 100.0);
            ini.Set("Graphics", "CameraDistance", tbCam.Value == 200 ? 0.0 : tbCam.Value / 100.0);
            ini.Set("Graphics", "HeatHaze", Math.Max(0, cbHeat.SelectedIndex));
            ini.Set("Graphics", "BloomResolution", Math.Max(0, cbBloomRes.SelectedIndex) + 1);

            ini.Set("Audio", "Engine", cbEngine.SelectedIndex == 1 ? 1 : 0);
            ini.Set("Audio", "EAX", chEax.Checked ? 1 : 0);
            ini.Set("Audio", "ReverbGain", tbReverb.Value / 100.0);

            ini.Set("General", "Log", chLog.Checked ? 1 : 0);

            for (int r = 0; r < KeyMap.Commands.Length; r++) keys.Map[KeyMap.Commands[r][0]] = RowKeys(r);
            keys.Save();
            return true;
        } catch (Exception e) {
            MessageBox.Show(this, L.T("Could not save: ", "Salvataggio non riuscito: ") + e.Message, Text, MessageBoxButtons.OK, MessageBoxIcon.Error);
            return false;
        }
    }

    // As a Steam launch option ("FSWConfig.exe" %command%) the game's command line is in args.
    void Launch() {
        try {
            var psi = args.Length > 0
                ? new ProcessStartInfo(args[0], string.Join(" ", args.Skip(1).Select(Quote)))
                : new ProcessStartInfo(Path.Combine(dir, "Launcher.exe"));
            psi.WorkingDirectory = dir;
            psi.UseShellExecute = false;
            Process.Start(psi);
        } catch (Exception e) {
            MessageBox.Show(this, L.T("Could not start the game: ", "Avvio del gioco non riuscito: ") + e.Message, Text, MessageBoxButtons.OK, MessageBoxIcon.Error);
        }
    }

    static string Quote(string a) { return a.IndexOfAny(new[] { ' ', '\t', '"' }) >= 0 ? "\"" + a.Replace("\"", "\\\"") + "\"" : a; }

    // ---- display modes of the primary monitor (the game uses adapter 0)
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Ansi)]
    struct DEVMODE {
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string dmDeviceName;
        public short dmSpecVersion, dmDriverVersion, dmSize, dmDriverExtra;
        public int dmFields, dmPositionX, dmPositionY, dmDisplayOrientation, dmDisplayFixedOutput;
        public short dmColor, dmDuplex, dmYResolution, dmTTOption, dmCollate;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string dmFormName;
        public short dmLogPixels;
        public int dmBitsPerPel, dmPelsWidth, dmPelsHeight, dmDisplayFlags, dmDisplayFrequency;
        public int dmICMMethod, dmICMIntent, dmMediaType, dmDitherType, dmReserved1, dmReserved2, dmPanningWidth, dmPanningHeight;
    }
    [DllImport("user32.dll", CharSet = CharSet.Ansi)]
    static extern bool EnumDisplaySettings(string dev, int mode, ref DEVMODE dm);

    static List<string> DisplayModes() {
        var set = new List<Size>();
        var dm = new DEVMODE();
        dm.dmSize = (short)Marshal.SizeOf(typeof(DEVMODE));
        for (int i = 0; EnumDisplaySettings(null, i, ref dm); i++) {
            var s = new Size(dm.dmPelsWidth, dm.dmPelsHeight);
            if (dm.dmBitsPerPel >= 32 && s.Width >= 640 && s.Height >= 480 && !set.Contains(s)) set.Add(s);
        }
        return set.OrderBy(s => s.Width).ThenBy(s => s.Height).Select(s => s.Width + " x " + s.Height).ToList();
    }
}