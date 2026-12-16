param([int]$Seconds = 6, [int]$W = 2400, [int]$H = 1080, [string]$Out = "$PSScriptRoot\test.h264")
# Fake phone: listens on 27183, sends HELLO, writes received video frames to an .h264 file.
$l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 27183)
$l.Start()
Write-Host "fake phone listening"
$c = $l.AcceptTcpClient(); $s = $c.GetStream()
function be32([int]$v) { [byte[]]@((($v -shr 24) -band 255), (($v -shr 16) -band 255), (($v -shr 8) -band 255), ($v -band 255)) }
$hello = [byte[]]@(1) + (be32 18) + [byte[]]@(0, 1) + (be32 $W) + (be32 $H) + (be32 60000) + (be32 400)
$s.Write($hello, 0, $hello.Length)
$f = [System.IO.File]::Create($Out)
$hdr = New-Object byte[] 5; $buf = New-Object byte[] (8MB)
function readN($arr, $n) { $o = 0; while ($o -lt $n) { $r = $s.Read($arr, $o, $n - $o); if ($r -le 0) { throw "eof" }; $o += $r } }
$sw = [Diagnostics.Stopwatch]::StartNew(); $frames = 0; $keys = 0; $bytes = 0
try {
    while ($sw.Elapsed.TotalSeconds -lt $Seconds) {
        readN $hdr 5
        $len = ([int]$hdr[1] -shl 24) -bor ([int]$hdr[2] -shl 16) -bor ([int]$hdr[3] -shl 8) -bor [int]$hdr[4]
        readN $buf $len
        if ($hdr[0] -eq 0x10) { Write-Host ("config codec={0} {1}x{2}" -f $buf[0], (($buf[1] -shl 24) -bor ($buf[2] -shl 16) -bor ($buf[3] -shl 8) -bor $buf[4]), (($buf[5] -shl 24) -bor ($buf[6] -shl 16) -bor ($buf[7] -shl 8) -bor $buf[8])) }
        elseif ($hdr[0] -eq 0x11) { $frames++; if ($buf[8] -band 1) { $keys++ }; $bytes += $len - 9; $f.Write($buf, 9, $len - 9) }
        if ($frames -eq 60) { $tf = [byte[]]@(2) + (be32 7) + [byte[]]@(1, 0, 0, 0x80, 0, 0x80, 0); $s.Write($tf, 0, $tf.Length); $tu = [byte[]]@(2) + (be32 7) + [byte[]]@(1, 0, 2, 0x80, 0, 0x80, 0); $s.Write($tu, 0, $tu.Length) }
    }
} finally { $f.Close(); $c.Close(); $l.Stop() }
Write-Host ("frames={0} keyframes={1} MB={2:N2}" -f $frames, $keys, ($bytes / 1MB))
