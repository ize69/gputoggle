# GPU Toggle

A small Windows system tray utility that enables or disables your NVIDIA GPU.

Left-click the tray icon to toggle the NVIDIA GPU. Right-click for the menu. Hover to see its state. The app will not disable the NVIDIA GPU unless another physical (PCI) GPU is enabled.

## Build

Requires Visual Studio 2022 with "Desktop development with C++", and CMake.

```
cmake -S . -B build -A x64
cmake --build build --config Release
```

The program is at `build\Release\GPUToggle.exe`. It asks for administrator rights.

## Start at sign-in

Windows does not start elevated programs from the Run key or the Startup folder, so use a scheduled task. In an administrator Command Prompt (adjust the path):

```
schtasks /Create /TN GPUToggle /TR "\"C:\Tools\GPUToggle.exe\"" /SC ONLOGON /RL HIGHEST
```

In Task Scheduler, under the task's Conditions tab, clear "Start the task only if the computer is on AC power" if you use a laptop.

Keep the exe in a folder that only administrators can write to (such as under `C:\Program Files`), because the task runs it elevated.