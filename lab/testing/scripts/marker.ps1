# Окно с крупной надписью для проверки демонстрации: marker.ps1 "текст" секунды
param([string]$Text = 'VEYON E2E DEMO', [int]$Seconds = 120)
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
$form = New-Object Windows.Forms.Form -Property @{ Text = 'E2E marker'; StartPosition = 'Manual'; Location = '1220,620'; Size = '660,320'; BackColor = 'Black' }
$label = New-Object Windows.Forms.Label -Property @{ Dock = 'Fill'; TextAlign = 'MiddleCenter'; ForeColor = 'Lime'; Text = $Text }
$label.Font = New-Object Drawing.Font('Consolas', 32, [Drawing.FontStyle]::Bold)
$form.Controls.Add($label)
$timer = New-Object Windows.Forms.Timer -Property @{ Interval = $Seconds * 1000 }
$timer.Add_Tick({ $form.Close() }); $timer.Start()
$form.TopMost = $true
[void]$form.ShowDialog()
