# STM32 Semaphore & Data Logger (Bare-metal vs HAL)

Đề tài môn Hệ thống nhúng thời gian thực: Tự hiện thực thư viện **Semaphore** (Binary, Counting, Recursive Mutex, Flush, Timeout) kèm bộ lập lịch cộng tác (cooperative scheduler) từ đầu trên vi điều khiển **STM32F103C8T6 (Blue Pill)**, áp dụng vào ứng dụng **Data Logger** và so sánh định lượng giữa hai hướng triển khai **Bare-metal** và **HAL**.

## 1. Thành viên nhóm & Phân công

| Thành viên | MSSV | Vai trò | Thư mục phụ trách |
| :--- | :---: | :--- | :--- |
| **Nguyễn Thành Tiến** | 24119092 | Lõi Semaphore & Ứng dụng | `core/`, `app/`, `test_pc/` |
| **Trần Trung Dũng** | 25119008 | Phiên bản Bare-metal | `port_bm/` |
| **Võ Hùng Minh** | 24119061 | Phiên bản HAL & Repo | `port_hal/` |

---

## 2. Cấu trúc thư mục

```text
stm32-semaphore/
├── core/               # Lõi dùng chung (KHÔNG sửa tự ý)
│   ├── port.h          # Giao diện phần cứng (hợp đồng giữa Core và Port)
│   ├── sched.h / .c    # Bộ lập lịch cộng tác & thống kê chu kỳ tải CPU
│   └── sem.h / .c      # Binary, Counting, Recursive Mutex, Flush, Timeout
├── app/                # Lớp ứng dụng dùng chung cho cả BM và HAL
│   ├── app.h           # Khai báo Data Logger & kịch bản T1–T6
│   ├── datalogger.c    # Data Logger mức tối thiểu + thống kê T8
│   └── demos.c         # (Đang cập nhật) Kịch bản độc lập T1–T6 & benchmark
├── port_bm/            # Hiện thực port_baremetal.c & project Bare-metal (Dũng)
├── port_hal/           # Hiện thực port_hal.c & project STM32CubeIDE HAL (Minh)
└── test_pc/            # Unit test chạy trực tiếp bằng GCC trên máy tính
    ├── port_stub.c
    └── main_test.c
```

---

## 3. Cấu hình phần cứng & Sơ đồ chân khóa cứng (STM32F103C8T6)

Cả hai phiên bản **Bare-metal** và **HAL** bắt buộc dùng chung cấu hình sau để đảm bảo phép đo `DWT->CYCCNT` và độ trễ công bằng:

| Hạng mục | Cấu hình / Chân kết nối | Ghi chú bắt buộc |
| :--- | :--- | :--- |
| **Clock hệ thống** | HSE 8 MHz + PLL ×9 = **72 MHz** | APB2 = 72 MHz, APB1 = 36 MHz (`TIM2` = 72 MHz), ADC = 12 MHz (`/6`) |
| **UART (Log PC)** | `USART1`: `PA9` (TX), `PA10` (RX), **115200 8N1** | Dùng chế độ **Polling** ở cả 2 bản |
| **ADC (Cảm biến)** | Cảm biến nhiệt độ nội `ADC1_IN16` *(hoặc `PA2` nếu có biến trở)* | Với `ADC1_IN16`: bật `TSVREFE` trong `ADC1->CR2`, Sample Time = `239.5 cycles` |
| **3 LED chỉ thị** | `PB12` (`LED_0`), `PB13` (`LED_1`), `PB14` (`LED_2`) | Nối tiếp điện trở 220–330Ω xuống GND (tránh `PB3/PB4/PA15`) |
| **2 Nút nhấn** | `PA0` (`EXTI0` – Start/Stop), `PA1` (`EXTI1` – Flush) | `Pull-up` nội, ngắt cạnh xuống (`Falling Edge`) |
| **Timer lấy mẫu** | `TIM2` (Update Interrupt) | Phát sự kiện định kỳ cho Data Logger và T3 |
| **Đo chu kỳ CPU** | Bộ đếm lõi `DWT->CYCCNT` | Bật `CoreDebug->DEMCR` (`TRCENA`) và `DWT->CTRL` (`CYCCNTENA`) |
| **Ưu tiên NVIC** | **Priority Group 4** (4 bit preemption, 0 bit sub) | Cố định: `TIM2 = 1`, `EXTI0/1 = 2`, `SysTick = 3` |

> **Lưu ý an toàn nguồn:** Khi cắm đồng thời **ST-Link V2** và **USB-TTL** vào máy tính, **chỉ lấy nguồn 3.3V từ ST-Link**. USB-TTL chỉ nối 3 dây `TX`, `RX`, `GND` — **KHÔNG nối chân `VCC`**.

---

## 4. Hướng dẫn ghép code cho Dũng (`port_bm`) và Minh (`port_hal`)

1. Thêm đường dẫn include tới `core/` và `app/` trong project STM32CubeIDE / Makefile.
2. Hiện thực đầy đủ các hàm khai báo trong `core/port.h` vào `port_baremetal.c` hoặc `port_hal.c`.
   * Lưu ý: `port_enter_critical()` phải lưu và trả về giá trị thanh ghi `PRIMASK` cũ, rồi `port_exit_critical(primask)` khôi phục lại để an toàn khi gọi lồng nhau.
3. Trong hàm `main()` của mỗi phiên bản, gọi đúng khung sau để chạy **Data Logger mức tối thiểu**:

```c
#include "port.h"
#include "sched.h"
#include "app.h"

int main(void) {
    port_init();

    /* Chu ky lay mau 100ms (100000 us), dung counting semaphore (1), dung mutex UART (1) */
    app_datalogger_init(100000u, 1u, 1u);

    while (1) {
        sched_run_once();
    }
}
```

4. Biên dịch và ghi lại số liệu kích thước Flash/RAM (`arm-none-eabi-size`) ở cả hai mức tối ưu **`-O0`** và **`-O2`**.

---

## 5. Chạy Unit Test phần lõi trên PC (không cần mạch STM32)

Yêu cầu đã cài `gcc` (MinGW-w64 trên Windows). Chạy lệnh sau tại thư mục gốc của repo:

```bash
gcc -Wall -Wextra -Icore core/sched.c core/sem.c test_pc/port_stub.c test_pc/main_test.c -o test_sem.exe
./test_sem.exe
```

Kết quả mong đợi: `==> TAT CA 5/5 UNIT TEST DEU PASS!` (kiểm chứng `WAIT_FIFO`/`WAIT_PRIO`, timeout giữa hàng chờ, Mutex ownership + recursive + chặn ISR unlock, `sem_flush`/`sem_delete`, và Counting burst).

---

## 6. Quy ước làm việc trên Git

* Không sửa trực tiếp file trong thư mục của thành viên khác.
* Không tự ý thay đổi chữ ký hàm trong `core/port.h` hoặc `core/sem.h` nếu chưa thống nhất với cả nhóm.
* Làm việc trên nhánh riêng (`feat/port-hal`, `feat/port-baremetal`, `feat/app-demos`) rồi tạo Pull Request gộp vào `main`.