@echo off
rem Builds DeformersLauncher.exe with the compiler that is part of Windows. Usage: build.cmd <output folder>
cd /d "%~dp0"
set NET=%WINDIR%\Microsoft.NET\Framework64\v4.0.30319
"%NET%\csc.exe" /nologo /target:winexe /optimize+ /platform:x64 /out:"%~1\DeformersLauncher.exe" /win32icon:..\src\dist\deformers.ico /win32manifest:app.manifest ^
 /resource:MainWindow.xaml,MainWindow.xaml /resource:..\src\dist\deformers.png,deformers.png /resource:items.txt,items.txt /resource:..\src\dist\logo\logo.png,logo.png ^
 /r:"%NET%\WPF\PresentationFramework.dll" /r:"%NET%\WPF\PresentationCore.dll" /r:"%NET%\WPF\WindowsBase.dll" /r:"%NET%\System.Xaml.dll" /r:System.Web.Extensions.dll /r:System.IO.Compression.dll /r:System.IO.Compression.FileSystem.dll Launcher.cs Pages.cs Online.cs Dht.cs Outfits.cs Setup.cs Updater.cs
