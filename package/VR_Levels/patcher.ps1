# Adds the Area 51 PCVR Mod's checkpoints and level fixes to your own level files, or undoes it.
# Run it through "Install VR levels.cmd" or "Undo VR levels.cmd". Works offline.
#
# Every file is recognised by its SHA-256 first. A level that isn't the original version is left
# alone. The finished file is checked before it replaces yours, and the originals are kept in
# VR_Levels\Backup.
param([switch]$Undo, [string]$GameDir = (Split-Path $PSScriptRoot -Parent))

$ErrorActionPreference = 'Stop'
$Backup = Join-Path $PSScriptRoot 'Backup'

Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

public static class A51Level
{
    class Prop { public int Name, Type; public byte[] Value; }
    class Obj { public int Type; public ulong Guid; public List<Prop> Props = new List<Prop>(); }

    class Reader
    {
        readonly byte[] b; readonly int start; int at;
        public Reader(byte[] bytes, int from) { b = bytes; start = from; }
        public int Bits(int n) { int v = 0; while (n-- > 0) { v = v << 1 | (b[start + (at >> 3)] >> (7 - (at & 7)) & 1); at++; } return v; }
        public byte[] Fixed(int bits)
        {
            if (bits == 1) return new byte[] { (byte)Bits(1) };
            var r = new byte[bits / 8]; for (int i = 0; i < r.Length; i++) r[i] = (byte)Bits(8); return r;
        }
        public byte[] Text()
        {
            var r = new byte[Bits(8)];
            for (int o = 0; o < r.Length * 8; )
            {
                int w = Math.Min(r.Length * 8 - o, 8 - at % 8), v = Bits(w);
                for (int j = 0; j < w; j++, o++) r[o >> 3] |= (byte)((v >> j & 1) << (o & 7));
            }
            return r;
        }
    }

    class Writer
    {
        readonly List<byte> b = new List<byte>(); int at;
        public int Used { get { return at; } }
        public void Bits(int v, int n) { while (n-- > 0) { if ((at & 7) == 0) b.Add(0); b[at >> 3] |= (byte)((v >> n & 1) << (7 - (at & 7))); at++; } }
        public void Text(byte[] t)
        {
            Bits(t.Length, 8);
            for (int o = 0; o < t.Length * 8; )
            {
                int w = Math.Min(t.Length * 8 - o, 8 - at % 8), v = 0;
                for (int j = 0; j < w; j++, o++) v |= (t[o >> 3] >> (o & 7) & 1) << j;
                Bits(v, w);
            }
        }
        public byte[] Done() { var r = new byte[(at + 7) / 8 + 1]; b.CopyTo(r); return r; }
    }

    static int Width(int type)
    {
        switch (type) { case 1: case 2: case 7: case 10: return 32; case 3: return 1; case 5: case 6: return 96; case 8: return 192; case 9: return 64; }
        return 0;   // a string
    }
    static int U32(byte[] b, int p) { return checked((int)BitConverter.ToUInt32(b, p)); }
    static void Put32(byte[] b, int p, int v) { BitConverter.GetBytes(v).CopyTo(b, p); }
    static void Put16(byte[] b, int p, int v) { BitConverter.GetBytes((ushort)v).CopyTo(b, p); }
    static int Align(int x) { return (x + 2047) / 2048 * 2048; }
    static byte[] Slice(byte[] b, int at, int n) { var r = new byte[n]; Buffer.BlockCopy(b, at, r, 0, n); return r; }
    static byte[] Hex(string s) { var r = new byte[s.Length / 2]; for (int i = 0; i < r.Length; i++) r[i] = Convert.ToByte(s.Substring(2 * i, 2), 16); return r; }

    static int FindEntry(byte[] dfs, string ext)
    {
        int index = U32(dfs, 36), strings = U32(dfs, 44);
        for (int i = 0; i < U32(dfs, 20); i++)
        {
            int e = index + 24 * i, p = strings + U32(dfs, e + 12), q = p;
            while (dfs[q] != 0) q++;
            if (Encoding.ASCII.GetString(dfs, p, q - p) == ext) return e;
        }
        throw new InvalidDataException("No " + ext + " in the level.");
    }

    // The original archive and one level's change lines in, the patched archive out.
    public static byte[][] Patch(byte[] data, byte[] dfs, string[] changes)
    {
        int binEntry = FindEntry(dfs, ".BIN_LEVEL"), dictEntry = FindEntry(dfs, ".LEV_DICT");
        byte[] bin = Slice(data, U32(dfs, binEntry + 16), U32(dfs, binEntry + 20));
        byte[] dict = Slice(data, U32(dfs, dictEntry + 16), U32(dfs, dictEntry + 20));
        int count = U32(bin, 6), total = U32(bin, 10), first = 18 + 16 * count;
        var original = new List<Obj>();
        var reader = new Reader(bin, first + 4 * total);
        for (int i = 0; i < count; i++)
        {
            int p = 18 + 16 * i, n = BitConverter.ToUInt16(bin, p + 2), from = U32(bin, p + 4);
            var o = new Obj { Type = BitConverter.ToUInt16(bin, p), Guid = BitConverter.ToUInt64(bin, p + 8) };
            for (int j = 0; j < n; j++)
            {
                int q = first + 4 * (from + j), t = BitConverter.ToUInt16(bin, q), w = Width(t);
                o.Props.Add(new Prop { Type = t, Name = BitConverter.ToUInt16(bin, q + 2), Value = w > 0 ? reader.Fixed(w) : reader.Text() });
            }
            original.Add(o);
        }

        var list = new List<Obj>(); var newNames = new StringBuilder(); Obj now = null;
        foreach (string line in changes)
        {
            string[] f = line.Split(' ');
            switch (f[0])
            {
                case "D": newNames.Append(line.Substring(2)).Append('\0'); break;
                case "K": list.AddRange(original.GetRange(int.Parse(f[1]), int.Parse(f[2]))); break;
                case "O": now = new Obj { Type = int.Parse(f[1]), Guid = Convert.ToUInt64(f[2], 16) }; list.Add(now); break;
                case "R": now.Props.AddRange(original[int.Parse(f[1])].Props.GetRange(int.Parse(f[2]), int.Parse(f[3]))); break;
                case "V": { Prop s = original[int.Parse(f[2])].Props[int.Parse(f[3])]; now.Props.Add(new Prop { Name = int.Parse(f[1]), Type = s.Type, Value = s.Value }); break; }
                case "=":
                    int type = int.Parse(f[2]);
                    now.Props.Add(new Prop { Name = int.Parse(f[1]), Type = type, Value = f[3] == "-" ? new byte[0] : Width(type) == 1 ? new byte[] { byte.Parse(f[3]) } : Hex(f[3]) });
                    break;
                default: throw new InvalidDataException("Unknown change: " + f[0]);
            }
        }

        var table = new byte[16 * list.Count]; var props = new MemoryStream(); var writer = new Writer(); int done = 0;
        for (int i = 0; i < list.Count; i++)
        {
            Obj o = list[i];
            Put16(table, 16 * i, o.Type); Put16(table, 16 * i + 2, o.Props.Count); Put32(table, 16 * i + 4, done);
            BitConverter.GetBytes(o.Guid).CopyTo(table, 16 * i + 8);
            foreach (Prop p in o.Props)
            {
                var entry = new byte[4]; Put16(entry, 0, p.Type); Put16(entry, 2, p.Name); props.Write(entry, 0, 4); done++;
                int w = Width(p.Type);
                if (w == 0) writer.Text(p.Value); else if (w == 1) writer.Bits(p.Value[0], 1); else foreach (byte v in p.Value) writer.Bits(v, 8);
            }
        }
        byte[] added = Encoding.ASCII.GetBytes(newNames.ToString()), stream = writer.Done(), head = Slice(bin, 0, 18);
        int dictLength = dict.Length + added.Length;
        Put32(head, 2, dictLength); Put32(head, 6, list.Count); Put32(head, 10, done); Put32(head, 14, (writer.Used + 7) / 8);

        // The original data stays where it is. The two rebuilt parts go after it.
        int binLength = 18 + table.Length + (int)props.Length + stream.Length;
        int binAt = Align(data.Length), dictAt = Align(binAt + binLength), size = Align(dictAt + dictLength);
        var result = new byte[size]; data.CopyTo(result, 0);
        int at = binAt;
        foreach (byte[] part in new[] { head, table, props.ToArray(), stream }) { part.CopyTo(result, at); at += part.Length; }
        dict.CopyTo(result, dictAt); added.CopyTo(result, dictAt + dict.Length);

        var newDfs = (byte[])dfs.Clone();
        Put32(newDfs, binEntry + 16, binAt); Put32(newDfs, binEntry + 20, binLength);
        Put32(newDfs, dictEntry + 16, dictAt); Put32(newDfs, dictEntry + 20, dictLength);
        Put32(newDfs, 48, size); Put32(newDfs, 8, 0);
        int crc = 0;
        foreach (byte v in newDfs) { crc ^= v << 8; for (int j = 0; j < 8; j++) crc = (crc << 1 ^ ((crc & 0x8000) != 0 ? 0x1021 : 0)) & 0xFFFF; }
        Put32(newDfs, 8, crc);
        return new[] { result, newDfs };
    }
}
'@

$sha = [Security.Cryptography.SHA256]::Create()
function Get-Sha([byte[]]$Bytes) { [BitConverter]::ToString($sha.ComputeHash($Bytes)).Replace('-', '').ToLowerInvariant() }

# Writes beside the target and checks it before it takes the target's place.
function Set-File([string]$Path, [byte[]]$Bytes, [string]$Expected) {
    $temp = "$Path.vrtemp"
    try {
        [IO.File]::WriteAllBytes($temp, $Bytes)
        if ((Get-Sha ([IO.File]::ReadAllBytes($temp))) -ne $Expected) { throw "Could not write $Path correctly." }
        if (Test-Path -LiteralPath $Path) { [IO.File]::Replace($temp, $Path, [NullString]::Value) } else { [IO.File]::Move($temp, $Path) }
    } finally { if (Test-Path -LiteralPath $temp) { Remove-Item -LiteralPath $temp -Force } }
}

function Invoke-Level($Level) {
    $dir = Join-Path $GameDir "LEVELS\CAMPAIGN\$($Level.Name)"
    $dataPath = Join-Path $dir 'LEVEL.000'; $dfsPath = Join-Path $dir 'LEVEL.DFS'
    if (-not (Test-Path -LiteralPath $dataPath) -or -not (Test-Path -LiteralPath $dfsPath)) { return 'SKIPPED: files not found' }
    $data = [IO.File]::ReadAllBytes($dataPath); $dfs = [IO.File]::ReadAllBytes($dfsPath)
    $dataSha = Get-Sha $data; $dfsSha = Get-Sha $dfs
    $dataPatched = $dataSha -eq $Level.NewData; $dfsPatched = $dfsSha -eq $Level.NewDfs
    if (-not ($dataPatched -or $dataSha -eq $Level.OldData) -or -not ($dfsPatched -or $dfsSha -eq $Level.OldDfs)) {
        return 'SKIPPED: not the original version, left as it is'
    }
    $keep = Join-Path $Backup $Level.Name; $keepData = Join-Path $keep 'LEVEL.000'; $keepDfs = Join-Path $keep 'LEVEL.DFS'

    if ($Undo) {
        if (-not $dataPatched -and -not $dfsPatched) { return 'already original' }
        # A patched .000 still starts with the whole original, so only the small .DFS needs the backup.
        if ($dataPatched) { $old = New-Object byte[] $Level.Size; [Array]::Copy($data, $old, $Level.Size) } else { $old = $data }
        if ((Get-Sha $old) -ne $Level.OldData) { return 'SKIPPED: could not rebuild the original' }
        if ($dfsPatched) {
            if (-not (Test-Path -LiteralPath $keepDfs)) { return 'SKIPPED: its backup is missing from VR_Levels\Backup' }
            $oldDfs = [IO.File]::ReadAllBytes($keepDfs)
            if ((Get-Sha $oldDfs) -ne $Level.OldDfs) { return 'SKIPPED: its backup is damaged' }
            Set-File $dfsPath $oldDfs $Level.OldDfs
        }
        if ($dataPatched) { Set-File $dataPath $old $Level.OldData }
        return 'original restored'
    }

    if ($dataPatched -and $dfsPatched) { return 'already installed' }
    if ($dataPatched) {   # stopped halfway last time
        $old = New-Object byte[] $Level.Size; [Array]::Copy($data, $old, $Level.Size); $data = $old
    }
    if ($dfsPatched) { return 'SKIPPED: its two files do not belong together' }
    $new = [A51Level]::Patch($data, $dfs, $Level.Changes)
    if ((Get-Sha $new[0]) -ne $Level.NewData -or (Get-Sha $new[1]) -ne $Level.NewDfs) { return 'SKIPPED: the result did not check out, nothing changed' }
    if (-not (Test-Path -LiteralPath $keep)) { New-Item -ItemType Directory -Path $keep -Force | Out-Null }
    Set-File $keepData $data $Level.OldData
    Set-File $keepDfs $dfs $Level.OldDfs
    # The old .DFS works with the new .000, so stopping between these two lines is harmless.
    if (-not $dataPatched) { Set-File $dataPath $new[0] $Level.NewData }
    Set-File $dfsPath $new[1] $Level.NewDfs
    return 'installed'
}

$titles = @{ ASCEND1 = 'Ascension'; BOARDING = 'Excavation 3'; CAVES = 'Caves'; EXIT = 'The Last Exit'; FLYNOBJS = 'UFO hangars'; HOTZONE = 'First Blue level' }
$failed = 0
try {
    if (-not (Test-Path -LiteralPath (Join-Path $GameDir 'A51.exe'))) { throw 'A51.exe was not found. Put the VR_Levels folder inside the AREA-51 game folder and run this again.' }
    if (Get-Process -Name A51 -ErrorAction SilentlyContinue) { throw 'The game is running. Close it and run this again.' }
    $levels = @(); $level = $null
    foreach ($line in [IO.File]::ReadAllLines((Join-Path $PSScriptRoot 'changes.dat'))) {
        if ($line.StartsWith('L ')) {
            $f = $line.Split(' ')
            $level = @{ Name = $f[1]; Size = [int]$f[2]; OldData = $f[3]; OldDfs = $f[4]; NewData = $f[5]; NewDfs = $f[6]; Lines = New-Object Collections.Generic.List[string] }
        } elseif ($line -eq 'E') { $level.Changes = $level.Lines.ToArray(); $levels += $level }
        elseif ($line) { $level.Lines.Add($line) }
    }
    foreach ($level in $levels) {
        $result = Invoke-Level $level
        if ($result.StartsWith('SKIPPED')) { $failed++ }
        Write-Host ('  {0,-18}{1}' -f $titles[$level.Name], $result)
    }
    Write-Host ''
    if ($failed) { Write-Host "$failed level(s) skipped. The game still works; those levels keep the files they had." }
    elseif ($Undo) { Write-Host 'Done. The levels are the original ones again.' }
    else { Write-Host 'Done. The VR checkpoints and level fixes are in.' }
} catch [UnauthorizedAccessException] {
    Write-Host 'Windows did not allow changes in this folder. Right-click the .cmd file and choose "Run as administrator".'
    $failed = 1
} catch {
    if ($_.Exception.InnerException -is [UnauthorizedAccessException]) { Write-Host 'Windows did not allow changes in this folder. Right-click the .cmd file and choose "Run as administrator".' }
    else { Write-Host "Stopped: $($_.Exception.Message)" }
    $failed = 1
}
exit [int]($failed -gt 0)
