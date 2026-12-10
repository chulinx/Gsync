# 在 Windows 上构建 Gsync 原生窗口应用（需已安装 Rust 与 .NET 8 SDK）
# 产物：dist\windows\Gsync.exe（同目录带 gsync-core.exe 守护进程）
# 注意：Windows 文件名不区分大小写，守护进程不能叫 gsync.exe，否则会覆盖 Gsync.exe
$ErrorActionPreference = "Stop"
Set-Location (Join-Path $PSScriptRoot "..")

Write-Host "==> 编译 Rust 核心"
cargo build --release -p gsync-cli

Write-Host "==> 编译 Windows 外壳"
dotnet publish desktop/windows/GsyncHost -c Release -r win-x64 --self-contained false -o dist/windows

Copy-Item target\release\gsync.exe dist\windows\gsync-core.exe -Force
Copy-Item assets\icon\Gsync.ico dist\windows\Gsync.ico -Force

Write-Host "完成：dist\windows\Gsync.exe"
Write-Host "双击运行，配置页显示在原生窗口内"
