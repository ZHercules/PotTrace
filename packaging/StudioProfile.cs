// Compiled by Windows PowerShell 5.1 and linked into the Studio panel.
using System;
using System.IO;
using System.Text.RegularExpressions;

namespace PotTrace.Compatibility
{
    public sealed class StudioProfile
    {
        private readonly string text;
        private readonly int offset;
        private readonly int length;
        private readonly string newline;
        public int? Renderer { get; private set; }

        public StudioProfile(string text)
        {
            if (string.IsNullOrWhiteSpace(text) || text.IndexOf('\0') >= 0 ||
                Regex.IsMatch(text, @"\r(?!\n)")) throw new InvalidDataException();
            this.text = text;
            newline = text.Contains("\r\n") ? "\r\n" : "\n";
            bool settings = false, found = false;
            int start = 0;
            while (start < text.Length)
            {
                int end = text.IndexOf('\n', start);
                end = end < 0 ? text.Length : end + 1;
                var line = text.Substring(start, end - start).Trim(' ', '\t', '\r', '\n');
                if (line.StartsWith("[", StringComparison.Ordinal))
                {
                    settings = line.Equals("[Settings]", StringComparison.OrdinalIgnoreCase);
                    if (settings)
                    {
                        if (found) throw new InvalidDataException();
                        found = true;
                        offset = end;
                    }
                }
                else if (line.Split('=')[0].Trim().Equals("VideoRen2", StringComparison.OrdinalIgnoreCase))
                {
                    int value;
                    int eq = line.IndexOf('=');
                    if (!settings || Renderer.HasValue || eq < 0 ||
                        !int.TryParse(line.Substring(eq + 1).Trim(), System.Globalization.NumberStyles.None,
                            System.Globalization.CultureInfo.InvariantCulture, out value))
                        throw new InvalidDataException();
                    Renderer = value;
                    offset = start;
                    length = end - start;
                }
                start = end;
            }
            if (!found) throw new InvalidDataException();
        }

        public bool Matches(bool modern)
        {
            return modern ? Renderer == 15 : !Renderer.HasValue;
        }

        // Only the numeric renderer setting may be written, never arbitrary backup text.
        public string WithRenderer(int? value)
        {
            if (value == Renderer) return text;
            if (!value.HasValue) return text.Remove(offset, length);
            string number = value.Value.ToString(System.Globalization.CultureInfo.InvariantCulture);
            if (Renderer.HasValue)
            {
                var digits = Regex.Match(text.Substring(offset, length), @"(?<==)[ \t]*([0-9]+)").Groups[1];
                if (!digits.Success) throw new InvalidDataException();
                return text.Remove(offset + digits.Index, digits.Length).Insert(offset + digits.Index, number);
            }
            string prefix = offset > 0 && text[offset - 1] != '\n' ? newline : "";
            return text.Insert(offset, prefix + "VideoRen2=" + number + newline);
        }
    }
}
