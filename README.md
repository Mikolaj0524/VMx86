<div align="center">

<img src="preview/logo.png">

# ———&emsp; VMx86 &emsp;———

**Hardware accelerated x86 virtualization for classic PC environments using WHP.**

<sup>It's designed and built to run OS, it contains a lot of bugs.</sup>

[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?style=for-the-badge&logo=cplusplus&logoColor=white)](https://isocpp.org/)
[![Platform](https://img.shields.io/badge/Windows-10%2F11%20x64-0078D6?style=for-the-badge&logo=windows&logoColor=white)](https://learn.microsoft.com/en-us/virtualization/api/)
[![Hypervisor](https://img.shields.io/badge/WHP-WinHvPlatform-10B981?style=for-the-badge&logo=intel&logoColor=white)](https://learn.microsoft.com/en-us/virtualization/api/hypervisor-platform/hypervisor-platform)
[![Architecture](https://img.shields.io/badge/Arch-x86%20%2F%20PC-8B5CF6?style=for-the-badge)](https://github.com)


<br><br><br>

#### **Virtualization** is based on using and executing instructions on real CPU, while emulating the rest of machine.

**VMx86** runs guest x86 code natively on your CPU via **Windows Hypervisor Platform** while emulating the rest of a classic PC - chipset, interrupts, DMA, VGA, and storage - from scratch in **C++20**.

No frameworks, just straightforward Win32 and WHP code capable of booting real BIOS ROMs, **FreeDOS**, **Windows NT 3.1**, and early **Slackware**.

<br>

---


<h2 hidden>Screenshots</h2>

### Boot (ASUS PI55T2P4)
<img src="preview/boot.png" alt="Boot" width="720">

### BIOS (ASUS PI55T2P4)
<img src="preview/bios.png" alt="BIOS" width="720">

### Windows NT 3.1
<img src="preview/win31.png" alt="Windows NT 3.1" width="720">

### Slackware (Console)
<img src="preview/slackware.png" alt="Slackware Console" width="720">

### Slackware (X Window GUI)
<img src="preview/slackware_gui.png" alt="Slackware X Window GUI" width="720">

### FreeDOS
<img src="preview/freedos.png" alt="FreeDOS" width="720">


---

## 💽 Emulated Components

| Component | Module (.h, .cpp) | Support | Notes |
| --- | --- | --- | --- |
| **WHP** | Program, GuestMemory | Core | vCPU loop, GPA, A20, HMA |
| **x86 Decoder** | X86Decoder | Partial | MMIO & I/O decoding |
| **I/O & PCI** | IoPortBus | Basic | I/O, IRQ routing, PCI |
| **PIC 8259** | Pic8259 | Cascade | Dual 8259A, IRQ, EOI |
| **PIT 8254** | Pit8254 | Basic | 3-ch 8254 timer |
| **RTC / CMOS** | CmosRtc | Basic | CMOS, clock, state |
| **DMA** | DmaController | Basic | Dual 8237A (e.g. FDC) |
| **IDE** | IdeController | Basic | ATA HDD, ATAPI CD-ROM |
| **Floppy** | FloppyController | Basic | 160 KB-2.88 MB, DMF |
| **VGA & Win32** | VgaDevice, VgaWindow | Basic | Text/gfx, vgabios.bin, window |
| **KBC 8042 (PS/2)** | Kbc8042 | Basic | 8042 KB/mouse, A20 |
| **ISA PnP** | IsaPnpController | Basic | Basic PnP config |

---

## 🛠️ Build & Run

</div>

```bash
git clone https://github.com/Mikolaj0524/VMx86.git
cd VMx86
```
<br>


1. Place your system BIOS `bios.bin`, `vgabios.bin`, optionally `floppy.bin`, `cdrom.bin` and `disk.bin` inside `Files/`.
2. Open the `.slnx` file in **Visual Studio** and select the `x64` configuration.
3. Build and run project directly in Visual Studio.

> **Controls:**  
> - Press **F11** to send `Ctrl + Alt + Del` to the guest.  
> - Click inside the window to capture the mouse; press **Right Ctrl** to release it.

---

<div align="center">

## 📜 License

This project is licensed under the **MIT License**. See [LICENSE](LICENSE) for more details.

</div>