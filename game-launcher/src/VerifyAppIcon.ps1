param([Parameter(Mandatory=$true)][string]$PackageRoot)
$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class GameLauncherIconResources
{
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    public static extern IntPtr LoadLibraryEx(string path, IntPtr file, uint flags);
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    public static extern IntPtr FindResource(IntPtr module, IntPtr name, IntPtr type);
    [DllImport("kernel32.dll", SetLastError=true)]
    public static extern uint SizeofResource(IntPtr module, IntPtr resource);
    [DllImport("kernel32.dll", SetLastError=true)]
    public static extern IntPtr LoadResource(IntPtr module, IntPtr resource);
    [DllImport("kernel32.dll", SetLastError=true)]
    public static extern IntPtr LockResource(IntPtr resource);
    [DllImport("kernel32.dll")]
    public static extern bool FreeLibrary(IntPtr module);

    public static byte[] Read(IntPtr module, int id, int type)
    {
        IntPtr resource = FindResource(module, new IntPtr(id), new IntPtr(type));
        if (resource == IntPtr.Zero) throw new InvalidOperationException("Missing resource " + type + "/" + id);
        int length = checked((int)SizeofResource(module, resource));
        IntPtr data = LockResource(LoadResource(module, resource));
        if (length <= 0 || data == IntPtr.Zero) throw new InvalidOperationException("Invalid icon resource");
        byte[] bytes = new byte[length];
        Marshal.Copy(data, bytes, 0, length);
        return bytes;
    }
}
'@

$sizes = @(16,20,24,32,40,48,64,96,128,256)
$ico = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot 'Assets\AppIcon.ico'))
$count = [BitConverter]::ToUInt16($ico,4)
if ($count -ne $sizes.Count) { throw 'Unexpected source ICO frame count' }
$expected = @{}
for ($i = 0; $i -lt $count; $i++) {
    $offset = 6 + 16 * $i
    $width = if ($ico[$offset] -eq 0) { 256 } else { [int]$ico[$offset] }
    $height = if ($ico[$offset+1] -eq 0) { 256 } else { [int]$ico[$offset+1] }
    $length = [BitConverter]::ToUInt32($ico,$offset+8)
    $dataOffset = [BitConverter]::ToUInt32($ico,$offset+12)
    if ($width -ne $height -or $width -notin $sizes -or $expected.ContainsKey($width) -or
        [BitConverter]::ToUInt16($ico,$offset+6) -ne 32 -or
        $length -lt 24 -or ([long]$dataOffset + $length) -gt $ico.Length) { throw 'Invalid source ICO frame' }
    $bytes = [byte[]]::new([int]$length)
    [Array]::Copy($ico,[int]$dataOffset,$bytes,0,[int]$length)
    $expected[$width] = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($bytes))
}
foreach ($relative in @('GameLauncher.exe','app\GameLauncher.exe')) {
    $path = (Resolve-Path (Join-Path $PackageRoot $relative)).Path
    $module = [GameLauncherIconResources]::LoadLibraryEx($path,[IntPtr]::Zero,0x22)
    if ($module -eq [IntPtr]::Zero) { throw "Cannot load icon resources: $relative" }
    try {
        $group = [GameLauncherIconResources]::Read($module,101,14)
        $count = [BitConverter]::ToUInt16($group,4)
        if ($count -ne $sizes.Count -or $group.Length -ne (6 + 14 * $count)) { throw "Wrong icon group: $relative" }
        $seen = @{}
        for ($i = 0; $i -lt $count; $i++) {
            $offset = 6 + 14 * $i
            $width = if ($group[$offset] -eq 0) { 256 } else { [int]$group[$offset] }
            $height = if ($group[$offset+1] -eq 0) { 256 } else { [int]$group[$offset+1] }
            $id = [BitConverter]::ToUInt16($group,$offset+12)
            $bytes = [GameLauncherIconResources]::Read($module,$id,3)
            $hash = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($bytes))
            if ($width -ne $height -or !$expected.ContainsKey($width) -or $seen.ContainsKey($width) -or
                $bytes.Length -ne [BitConverter]::ToUInt32($group,$offset+8) -or
                $hash -ne $expected[$width]) { throw "Icon frame mismatch: $relative / $width" }
            $seen[$width] = $true
        }
        Write-Host "Verified embedded icon: $relative ($($sizes -join ', ') px)"
    } finally {
        [void][GameLauncherIconResources]::FreeLibrary($module)
    }
}
