# TARS BK7258 Hello World

最小验证固件：驱动测试 LED（BK7258_L Pin9 / GPIO P25，对应原理图 LED2），
每 500 ms 翻转一次，并通过 DL_UART0 / UART0 输出日志。

## 硬件对应

```text
BK7258_L Pin9 / GPIO P25 -> R25(1.5kΩ) -> LED2 -> GND
LED2 高电平点亮
串口日志：CH340K UART0，115200 8N1
```

> 注意：PCB 上 R37/R38 已交叉返修，CH340K TXD -> Pin36/P10/RX，
> CH340K RXD <- Pin37/P11/TX。

## 直接烧录

仓库已附带编译好的完整镜像：

```text
firmware/hello/all-app.bin
```

SHA256：

```text
40e8c940ed01fe4c39f07f0a6f87aea0a6395f5398893fec01c0f8709caccd06
```

在线烧录工具中选择该 BIN，起始地址 `0x0`，点击烧录。烧录完成后自动打开的
串口日志（或手动打开 `/dev/cu.wchusbserial*`，115200）应持续输出：

```text
TARS_HELLO: Hello from TARS BK7258! Test LED on Pin9 / GPIO P25
TARS_HELLO: P25 LED ON
TARS_HELLO: P25 LED OFF
...
```

同时板载 LED2 以约 1 Hz 周期闪烁。

## 从源码编译

基于 Armino SMP SDK `release/v3.1.1.9`（工具链 gcc-arm-none-eabi 10.3-2021.10）：

```bash
git clone -b release/v3.1.1.9 --depth 1 \
  https://gitee.com/bekencorp/bk_avdk_smp.git bk_avdk_smp
cp -a firmware/hello bk_avdk_smp/projects/hello
cd bk_avdk_smp
make bk7258 PROJECT=hello
```

生成文件：

```text
build/bk7258/hello/package/all-app.bin
```

## 代码说明

- `ap/ap_main.c`：初始化 GPIO，配置 GPIO_25 为推挽输出，循环翻转并打印日志。
- `ap/config/bk7258_ap/usr_gpio_cfg.h`：把 GPIO_25 从默认 LCD_G6 复用改为普通 GPIO 输出。
- `cp/cp_main.c`：最小 CP 入口，负责拉起 CP1 并初始化系统日志通道。
