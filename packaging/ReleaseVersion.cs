// Shared by the Windows PowerShell 5.1 installer and the .NET statistics window.
// PotTrace versions are major.minor.patch with an optional prerelease suffix.
using System;
using System.Text.RegularExpressions;

namespace PotTrace.Versioning
{
    public static class ReleaseVersion
    {
        private static readonly Regex Pattern = new Regex(
            @"\A(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)(?:-([0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*))?\z");

        private static bool Numeric(string part)
        {
            foreach (char c in part)
                if (c < '0' || c > '9') return false;
            return true;
        }

        public static bool IsValid(string value)
        {
            if (string.IsNullOrEmpty(value) || value.Length > 96) return false;
            var match = Pattern.Match(value);
            if (!match.Success) return false;
            foreach (var part in match.Groups[4].Value.Split('.'))
                if (part.Length > 1 && part[0] == '0' && Numeric(part)) return false;
            return true;
        }

        private static int ComparePart(string a, string b)
        {
            bool left = Numeric(a), right = Numeric(b);
            if (left != right) return left ? -1 : 1;
            // Already validated without leading zeros. Avoid integer overflow.
            if (left && a.Length != b.Length) return a.Length.CompareTo(b.Length);
            return string.CompareOrdinal(a, b);
        }

        public static int Compare(string a, string b)
        {
            if (!IsValid(a) || !IsValid(b)) throw new FormatException("Invalid PotTrace version");
            var left = a.Split(new[] { '-' }, 2);
            var right = b.Split(new[] { '-' }, 2);
            int core = CompareParts(left[0], right[0]);
            if (core != 0) return core;
            if (left.Length != right.Length) return right.Length.CompareTo(left.Length);
            return left.Length == 1 ? 0 : CompareParts(left[1], right[1]);
        }

        private static int CompareParts(string a, string b)
        {
            var left = a.Split('.');
            var right = b.Split('.');
            for (int i = 0; i < Math.Min(left.Length, right.Length); ++i)
            {
                int result = ComparePart(left[i], right[i]);
                if (result != 0) return result;
            }
            return left.Length.CompareTo(right.Length);
        }
    }
}
