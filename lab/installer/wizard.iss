; Окна установки Veyon там, где его ещё нет. Всю работу делает setup.ps1 — мастер только спрашивает и показывает.
; Собирается build.ps1, запускается из setup.cpp: wizard.exe /PAYLOAD="папка распакованного установщика"
; Цвета — из master/src/MapTheme.h: ActionFill #C94B00 (в Inno порядок байтов обратный: $00BBGGRR)

[Setup]
AppId={{6E0D2B9A-6B0F-4E55-9B1B-7C1E5B0B4A11}
AppName=Veyon CCU
AppVersion={#Version}
AppPublisher=Колледж Каспийского университета
DefaultDirName={autopf}\Veyon
DirExistsWarning=no
DisableWelcomePage=no
DisableDirPage=no
DisableProgramGroupPage=yes
Uninstallable=no
; своих файлов у мастера нет: без этого он пишет, что нужно 0 МБ
ExtraDiskSpaceRequired=262144000
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputBaseFilename=wizard
WizardStyle=modern
SetupIconFile=logo.ico
WizardImageFile=wizard-164.bmp,wizard-328.bmp
WizardSmallImageFile=small-55.bmp,small-110.bmp

[Languages]
Name: "ru"; MessagesFile: "compiler:Languages\Russian.isl"

[Messages]
WelcomeLabel1=Установка Veyon CCU
WelcomeLabel2=Программа управления компьютерным классом.%n%nДальше выберите, какой это компьютер — ученика или преподавателя, — и папку установки. Сама установка займёт пару минут.
FinishedHeadingLabel=Veyon CCU установлен
ClickFinish=Нажмите «Завершить», чтобы закрыть окно.
SelectDirLabel3=Veyon CCU будет установлен в эту папку. Лучше её не менять: обычный пользователь не может подменить в ней файлы.

[Code]
const
  Accent = $004BC9;

var
  RolePage: TInputOptionWizardPage;
  RoleInfo: TNewStaticText;
  SetupCode: Integer;

function WithMaster: Boolean;
begin
  Result := RolePage.SelectedValueIndex = 1;
end;

function RoleText(Master: Boolean): String;
begin
  if Master then
    Result := 'Будет установлено всё, что и на компьютер ученика, и ещё:' + #13#10 +
      '•  Veyon CCU Master — окно управления классом: экраны учеников, демонстрация, блокировка, ' +
      'экзамен, файлы, запись экранов. Ярлык — на рабочем столе и в меню «Пуск»;' + #13#10 +
      '•  программа показа экрана на интерактивные доски — запускается сама при входе в Windows.' + #13#10#13#10 +
      'Выбирайте для компьютера преподавателя в кабинете и для компьютера администратора.'
  else
    Result := 'Будет установлено:' + #13#10 +
      '•  служба Veyon — через неё преподаватель видит экран этого компьютера, показывает свой экран, ' +
      'блокирует, отправляет сообщения и файлы;' + #13#10 +
      '•  дополнения Veyon CCU — экзамен, панель управления Windows, файлы компьютера.' + #13#10#13#10 +
      'Окна управления классом здесь не будет: этим компьютером управляют с компьютера преподавателя. ' +
      'Выбирайте для всех компьютеров, за которыми сидят студенты.';
end;

procedure RoleChanged(Sender: TObject);
begin
  RoleInfo.Caption := RoleText(RolePage.SelectedValueIndex = 1);
end;

procedure InitializeWizard;
begin
  SetupCode := 1;
  RolePage := CreateInputOptionPage(wpWelcome, 'Какой это компьютер', 'От этого зависит, какие программы будут установлены',
    'Выберите один вариант:', True, False);
  RolePage.Add('Компьютер ученика — за ним сидит студент');
  RolePage.Add('Компьютер преподавателя или администратора — отсюда управляют классом');
  RolePage.SelectedValueIndex := 0;
  RolePage.CheckListBox.Height := ScaleY(52);
  RolePage.CheckListBox.OnClickCheck := @RoleChanged;

  // что именно установится при выбранном варианте
  RoleInfo := TNewStaticText.Create(RolePage);
  RoleInfo.Parent := RolePage.Surface;
  RoleInfo.Left := 0;
  RoleInfo.Top := RolePage.CheckListBox.Top + RolePage.CheckListBox.Height + ScaleY(14);
  RoleInfo.Width := RolePage.SurfaceWidth;
  RoleInfo.AutoSize := False;
  RoleInfo.WordWrap := True;
  RoleInfo.Height := RolePage.SurfaceHeight - RoleInfo.Top;
  RoleChanged(nil);

  WizardForm.Color := clWhite;
  WizardForm.MainPanel.Color := clWhite;
  WizardForm.InnerPage.Color := clWhite;
  WizardForm.PageNameLabel.Font.Color := Accent;
  WizardForm.WelcomeLabel1.Font.Color := Accent;
  WizardForm.FinishedHeadingLabel.Font.Color := Accent;
end;

function UpdateReadyMemo(Space, NewLine, MemoUserInfoInfo, MemoDirInfo, MemoTypeInfo, MemoComponentsInfo,
  MemoGroupInfo, MemoTasksInfo: String): String;
begin
  Result := 'Компьютер:' + NewLine + Space;
  if WithMaster then
    Result := Result + 'преподавателя или администратора' + NewLine + NewLine + 'Будет установлено:' + NewLine +
      Space + 'служба Veyon и дополнения Veyon CCU' + NewLine +
      Space + 'Veyon CCU Master — окно управления классом' + NewLine +
      Space + 'программа показа экрана на интерактивные доски'
  else
    Result := Result + 'ученика' + NewLine + NewLine + 'Будет установлено:' + NewLine +
      Space + 'служба Veyon и дополнения Veyon CCU (без окна управления классом)';
  Result := Result + NewLine + NewLine + MemoDirInfo;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Payload, Options: String;
  Code: Integer;
begin
  if CurStep <> ssPostInstall then
    Exit;
  Payload := ExpandConstant('{param:PAYLOAD}');
  if not FileExists(Payload + '\setup.ps1') then
    Exit;
  Options := '-NoProfile -NonInteractive -ExecutionPolicy Bypass -File setup.ps1';
  if WithMaster then
    Options := Options + ' -Master';
  Options := Options + ' -Dir "' + RemoveBackslashUnlessRoot(WizardDirValue) + '"';
  WizardForm.StatusLabel.Caption := 'Устанавливаю Veyon CCU — это займёт пару минут…';
  // сколько осталось, setup.ps1 не сообщает: полоса просто бежит
  WizardForm.ProgressGauge.Style := npbstMarquee;
  if Exec(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'), Options, Payload, SW_HIDE,
          ewWaitUntilTerminated, Code) then
    SetupCode := Code;
end;

procedure CurPageChanged(CurPageID: Integer);
var
  Text: String;
begin
  if CurPageID <> wpFinished then
    Exit;
  case SetupCode of
    0: Text := 'Всё готово.';
    3010: Text := 'Всё готово. Перезагрузите компьютер.';
    4: Text := 'Veyon CCU установлен, но удалённое управление не включилось. Подробности: C:\ProgramData\Veyon-lab-setup.log';
    3: Text := 'Открыт Veyon CCU Master. Закройте его и запустите установщик ещё раз.';
  else
    Text := 'Установка не удалась. Подробности: C:\ProgramData\Veyon-lab-setup.log';
  end;
  if (SetupCode <> 0) and (SetupCode <> 3010) and (SetupCode <> 4) then
    WizardForm.FinishedHeadingLabel.Caption := 'Veyon CCU не установлен';
  WizardForm.FinishedLabel.Caption := Text + #13#10#13#10 + 'Нажмите «Завершить», чтобы закрыть окно.';
end;

function GetCustomSetupExitCode: Integer;
begin
  Result := SetupCode;
end;
