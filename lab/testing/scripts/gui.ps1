# Управление окнами Veyon Master для сквозных проверок: . .\gui.ps1
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Drawing, System.Windows.Forms
Add-Type @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public static class Win {
	public delegate bool EnumProc(IntPtr h, IntPtr l);
	[StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
	[DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
	[DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc p, IntPtr l);
	[DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
	[DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
	[DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
	[DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
	[DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
	[DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
	[DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
	[DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
	[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
	[DllImport("user32.dll")] public static extern void mouse_event(uint f, int x, int y, int data, UIntPtr extra);
	public static List<IntPtr> WindowsOf(uint pid) {
		var found = new List<IntPtr>();
		EnumWindows((h, l) => { uint p; GetWindowThreadProcessId(h, out p); if (p == pid && IsWindowVisible(h)) found.Add(h); return true; }, IntPtr.Zero);
		return found;
	}
}
'@
[void][Win]::SetProcessDPIAware()
$script:E2E = "$env:LOCALAPPDATA\Veyon-e2e"
$script:Shots = Join-Path (Split-Path $PSScriptRoot) 'screenshots'
New-Item -ItemType Directory -Force $script:Shots | Out-Null

function Get-Master { Get-Process veyon-master -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$script:E2E\*" } | Select-Object -First 1 }

# все видимые окна проверяемого Master, верхние первыми
function Get-Windows {
	$process = Get-Master
	if (-not $process) { return }
	foreach ($h in [Win]::WindowsOf($process.Id)) {
		$title = New-Object Text.StringBuilder 200
		[void][Win]::GetWindowText($h, $title, 200)
		$r = New-Object Win+RECT
		[void][Win]::GetWindowRect($h, [ref]$r)
		if ($r.Right - $r.Left -gt 40) { [pscustomobject]@{ Handle = $h; Title = $title.ToString(); X = $r.Left; Y = $r.Top; W = $r.Right - $r.Left; H = $r.Bottom - $r.Top } }
	}
}

function Save-Shot([string]$Name, $Window = (Get-Windows | Select-Object -First 1)) {
	$bitmap = New-Object Drawing.Bitmap $Window.W, $Window.H
	$graphics = [Drawing.Graphics]::FromImage($bitmap)
	$dc = $graphics.GetHdc()
	[void][Win]::PrintWindow($Window.Handle, $dc, 2)
	$graphics.ReleaseHdc($dc)
	$path = Join-Path $script:Shots "$Name.png"
	$bitmap.Save($path)
	$graphics.Dispose(); $bitmap.Dispose()
	$path
}

function Get-Elements($Window = (Get-Windows | Select-Object -First 1)) {
	$root = [Windows.Automation.AutomationElement]::FromHandle($Window.Handle)
	$all = $root.FindAll([Windows.Automation.TreeScope]::Descendants, [Windows.Automation.Condition]::TrueCondition)
	foreach ($element in $all) {
		$c = $element.Current
		if ($c.IsOffscreen -or $c.BoundingRectangle.IsEmpty) { continue }
		[pscustomobject]@{
			Type = $c.ControlType.ProgrammaticName -replace '^ControlType\.'; Name = $c.Name; Id = ($c.AutomationId -split '\.')[-1]
			Enabled = $c.IsEnabled; X = [int]($c.BoundingRectangle.X + $c.BoundingRectangle.Width / 2)
			Y = [int]($c.BoundingRectangle.Y + $c.BoundingRectangle.Height / 2); Element = $element
		}
	}
}

function Set-Front($Window) {
	[void][Win]::SetForegroundWindow($Window.Handle)
	Start-Sleep -Milliseconds 200
}

# настоящий щелчок мышью по точке экрана; не щёлкает, если сверху чужое окно
function Invoke-Click([int]$X, [int]$Y, [switch]$Right, [switch]$Double) {
	$owner = 0
	$front = [Win]::GetForegroundWindow()
	[void][Win]::GetWindowThreadProcessId($front, [ref]$owner)
	if ($owner -ne (Get-Master).Id) { Set-Front (Get-Windows | Select-Object -First 1) }
	[void][Win]::GetWindowThreadProcessId([Win]::GetForegroundWindow(), [ref]$owner)
	if ($owner -ne (Get-Master).Id) { throw 'Master не на переднем плане, щелчок отменён' }
	[void][Win]::SetCursorPos($X, $Y)
	Start-Sleep -Milliseconds 120
	$down, $up = if ($Right) { 8, 16 } else { 2, 4 }
	foreach ($i in 1..$(if ($Double) { 2 } else { 1 })) {
		[Win]::mouse_event($down, 0, 0, 0, [UIntPtr]::Zero); [Win]::mouse_event($up, 0, 0, 0, [UIntPtr]::Zero)
		Start-Sleep -Milliseconds 60
	}
	Start-Sleep -Milliseconds 400
}

# щелчок по элементу по objectName (Id) или тексту
function Invoke-Element([string]$Id, [string]$Name, $Window = (Get-Windows | Select-Object -First 1)) {
	$found = @(Get-Elements $Window | Where-Object { ($Id -and $_.Id -eq $Id) -or ($Name -and $_.Name -eq $Name) })
	if (-not $found) { throw "нет элемента $Id$Name" }
	if (-not $found[0].Enabled) { throw "элемент $Id$Name недоступен" }
	Set-Front $Window
	Invoke-Click $found[0].X $found[0].Y
}
