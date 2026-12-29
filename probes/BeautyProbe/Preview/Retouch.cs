using System.Windows;

namespace PotTrace.BeautyPreview;

// Must match Retouch.h. No landmarks or adjustments are written to disk.
internal enum Tool { Move, Expand, Contract, Correct, Protect, Restore }
internal readonly record struct Stroke(Tool Tool, int Index, float X, float Y, float Radius, float Strength)
{
    public bool Valid => Tool is >= Tool.Move and <= Tool.Restore && Index is >= 0 and < 468 &&
        X is >= -1 and <= 1 && Y is >= -1 and <= 1 && Radius is >= .15f and <= 1 && Strength is >= 0 and <= 1;
}

internal sealed record Retouch(int Target, Stroke[] Strokes, bool Interactive, int Opacity, int Tint,
    bool Thick, bool Compare = false, bool Sync = false);

internal sealed class RetouchHistory
{
    public const int Limit = 24;
    private readonly List<Stroke> strokes = [];
    private int cursor;
    public int Target { get; private set; }
    public Stroke[] Current { get; private set; } = [];
    public bool CanRedo => cursor < strokes.Count;
    public bool CanUndo => cursor > 0;
    public bool Add(int track, Stroke stroke)
    {
        if (track <= 0 || (Target != 0 && track != Target) || !stroke.Valid || cursor >= Limit) return false;
        Target = track;
        strokes.RemoveRange(cursor, strokes.Count - cursor);
        strokes.Add(stroke);
        return Redo();
    }
    public bool Undo()
    {
        if (!CanUndo) return false;
        Current = strokes.Take(--cursor).ToArray();
        return true;
    }
    public bool Redo()
    {
        if (!CanRedo) return false;
        Current = strokes.Take(++cursor).ToArray();
        return true;
    }
    public void Clear()
    {
        strokes.Clear();
        Current = [];
        Target = cursor = 0;
    }
    public bool Lost(int[] visible, bool sync = false)
    {
        if (Target == 0 || visible.Contains(Target) || sync) return false;
        Clear();
        return true;
    }
}

internal sealed record HitFrame(nint Surface, int[] Tracks, int Left, int Top, int Right, int Bottom, float[] XY)
{
    public byte[] Letters { get; init; } = [];
    public int SelectedLetter { get; init; }
    public string Legend()
    {
        var visible = Letters.Select(code => code is >= 65 and <= 90 ? ((char)code).ToString() : L.T("待确认"));
        string text = Tracks.Length == 0 ? L.T("当前画面无可用人脸") : L.F($"当前画面  {string.Join(" · ", visible)}");
        return SelectedLetter is >= 'A' and <= 'Z' ? L.F($"{text}     精修目标  {(char)SelectedLetter}") : text;
    }

    public Point Vertex(int face, int index, double width, double height)
    {
        int n = (face * 468 + index) * 2;
        return new(XY[n] * width, XY[n + 1] * height);
    }
}

internal readonly record struct Pick(int Track, int Index, Point Center, Vector Axis)
{
    public Stroke Drag(Tool tool, Vector delta, float radius, float strength)
    {
        // Reverse the operation on input so the history stores replayable,
        // non-negative stroke weights, including for protection and restore.
        if (strength < 0)
        {
            if (tool is Tool.Move or Tool.Correct) delta = -delta;
            tool = tool switch
            {
                Tool.Expand => Tool.Contract, Tool.Contract => Tool.Expand,
                Tool.Protect => Tool.Restore, Tool.Restore => Tool.Protect, _ => tool
            };
            strength = -strength;
        }
        double x = Vector.Multiply(delta, Axis) / Axis.LengthSquared;
        double y = Vector.CrossProduct(Axis, delta) / Axis.LengthSquared;
        return new(tool, Index, (float)Math.Clamp(x, -1, 1), (float)Math.Clamp(y, -1, 1), radius, strength);
    }

    public static Pick? Nearest(HitFrame frame, Point mouse, double width, double height, int target)
    {
        Pick? selected = null;
        double best = double.MaxValue;
        for (int f = 0; f < frame.Tracks.Length; ++f)
        {
            int id = frame.Tracks[f];
            if (id <= 0 || (target != 0 && target != id)) continue;
            Point At(int i) => frame.Vertex(f, i, width, height);
            Vector axis = ((At(362) - At(133)) + (At(263) - At(33))) / 2;
            if (!(axis.Length >= 5)) continue;
            for (int i = 0; i < 468; ++i)
            {
                Point p = At(i);
                double d = (mouse - p).Length;
                if (d < best && d <= Math.Max(9, axis.Length * .23))
                {
                    selected = new(id, i, p, axis);
                    best = d;
                }
            }
        }
        return selected;
    }
}
