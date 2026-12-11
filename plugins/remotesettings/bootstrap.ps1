$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
# stdin и stdout — байты UTF-8: кодировка консоли на разных ПК разная
$in = (New-Object IO.StreamReader([Console]::OpenStandardInput(), [Text.Encoding]::UTF8)).ReadToEnd() | ConvertFrom-Json
try { $answer = @(& ([scriptblock]::Create($in.script)) $in.request)[-1] } catch { $answer = @{ v = 1; error = "$($_.Exception.Message)" } }
$bytes = [Text.Encoding]::UTF8.GetBytes((ConvertTo-Json $answer -Depth 8 -Compress))
$out = [Console]::OpenStandardOutput()
$out.Write($bytes, 0, $bytes.Length)
$out.Flush()
