# AppNetBlocker

**Cắt mạng của một ứng dụng Windows — cùng các tiến trình nó khởi chạy — mà không đụng tới thứ gì khác.**

AppNetBlocker là tiện ích Windows gọn nhẹ, chặn lưu lượng đi vào (Inbound), đi ra (Outbound) hoặc cả hai của một ứng
dụng được chọn. Công cụ dùng trực tiếp Windows Filtering Platform (WFP), không cần driver, giao diện WinUI 3 theo ngôn
ngữ thiết kế Fluent của Windows 11.

*English: [README.md](README.md)*

## Tính năng

- **Chặn theo ứng dụng** — chọn từ danh sách ứng dụng đang chạy (ứng dụng có cửa sổ xếp trước, có ô tìm kiếm) hoặc duyệt tới file `.exe` bất kỳ.
- **Chọn hướng chặn** — chỉ Outbound, chỉ Inbound, hoặc cả hai.
- **Tiến trình con** — exe do ứng dụng bị chặn khởi chạy được phát hiện và chặn theo. Có ba chế độ: *exe con trong thư
  mục ứng dụng* (mặc định), *mọi tiến trình con*, hoặc *không chặn*. Có thể loại trừ từng exe con.
- **Tuỳ chọn localhost** — mặc định vẫn cho phép kết nối nội bộ, vì nhiều ứng dụng tự giao tiếp qua `127.0.0.1`.
- **Luật bền vững** — luật có thể giữ hiệu lực khi AppNetBlocker không chạy và sau khi khởi động lại máy.
- **Chạy ở khay hệ thống** — đóng cửa sổ vẫn tiếp tục theo dõi; có tuỳ chọn chạy cùng Windows.
- **Gỡ sạch** — một lệnh (hoặc trình gỡ cài đặt) xoá toàn bộ filter mà công cụ đã thêm.
- **Không driver, không service** — chỉ dùng filter WFP ở user mode, thuộc provider và sublayer riêng.

## Cách hoạt động

Với mỗi exe bị chặn, AppNetBlocker thêm filter `BLOCK` so khớp theo danh tính ứng dụng
(`FWPM_CONDITION_ALE_APP_ID`) tại các layer WFP:

| Hướng | Layer |
|-------|-------|
| Outbound | `FWPM_LAYER_ALE_AUTH_CONNECT_V4` / `_V6` |
| Inbound  | `FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4` / `_V6` |

Khi bật tuỳ chọn localhost, filter có thêm điều kiện để không khớp lưu lượng loopback.

WFP ở user mode chỉ so khớp được theo **đường dẫn exe**, không theo PID. Vì vậy tiến trình con được xử lý bằng cách
theo dõi cây tiến trình rồi thêm filter cho các exe tìm thấy:

- một phiên ETW trên `Microsoft-Windows-Kernel-Process` báo mọi lần tạo tiến trình, kể cả tiến trình sống rất ngắn;
- quét danh sách tiến trình mỗi 300 ms để bao phủ các tiến trình đã chạy sẵn và làm phương án dự phòng.

Exe phát hiện được lưu kèm luật, nên lần chạy sau sẽ bị chặn ngay từ gói tin đầu tiên.

## Giới hạn

Hãy đọc phần này trước khi tin dùng công cụ.

- **Lần đầu một exe con mới xuất hiện có thể lọt.** Exe con chưa từng được thấy có thể kết nối trước khi filter của nó
  được tạo. Khi thử nghiệm, một exe con chạy nhanh (`curl`) đã hoàn thành trọn một yêu cầu ở lần chạy đầu và bị chặn từ
  lần thứ hai. Muốn bịt khe hở này cần driver WFP callout ở kernel mode.
- **Luật gắn theo file, không theo tiến trình.** Exe con bị chặn ở mọi nơi nó chạy. Ở chế độ *mọi tiến trình con*,
  chương trình dùng chung mà ứng dụng gọi (trình duyệt, `cmd.exe`, `msedgewebview2.exe`…) sẽ mất mạng toàn hệ thống cho
  đến khi bạn loại trừ nó trong danh sách exe con.
- **Exe con mới chỉ được phát hiện khi AppNetBlocker đang chạy** (kể cả ở khay).
- **DNS vẫn phân giải được.** Việc phân giải tên do dịch vụ DNS Client của Windows làm thay ứng dụng; kết nối thì bị chặn.
- **Ngoài phạm vi:** ứng dụng Store (UWP/MSIX) và lưu lượng do dịch vụ hệ thống thực hiện thay ứng dụng.
- **Không phải ranh giới bảo mật.** Ứng dụng chạy bằng quyền quản trị có thể gỡ filter.
- Một số exe hệ thống quan trọng (`svchost.exe`, `lsass.exe`…) không bao giờ được tự động thêm làm exe con.

## Yêu cầu

- Windows 11, x64. Chỉ mới phát triển và thử trên Windows 11; chưa thử trên Windows 10.
- Quyền Administrator (bắt buộc để thêm filter WFP).
- [Windows App Runtime 1.7](https://learn.microsoft.com/windows/apps/windows-app-sdk/downloads). Nếu thiếu, ứng dụng sẽ
  đề nghị mở trang tải khi khởi động lần đầu.

## Build

Cần Visual Studio 2022 với workload **Desktop development with C++** (MSVC, Windows SDK, CMake, Ninja).
**Không** cần bộ công cụ UWP/XAML.

```bat
build.bat
```

Kết quả nằm trong `build\`:

```
AppNetBlocker.exe
Microsoft.WindowsAppRuntime.Bootstrap.dll    (phải nằm cạnh file exe)
```

Có thể truyền tuỳ chọn CMake qua script, ví dụ `build.bat -DANB_ASINVOKER=ON` để có bản phát triển không yêu cầu nâng
quyền (giao diện chạy được, việc chặn thì không).

### Ghi chú về bản build

- Giao diện là WinUI 3 viết bằng C++/WinRT. Không có bước biên dịch XAML: markup nằm trong
  [`src/main.cpp`](src/main.cpp) và được nạp lúc chạy bằng `XamlReader`.
- Header C++/WinRT được sinh lúc cấu hình CMake từ metadata trong
  [`third_party/windowsappsdk`](third_party/windowsappsdk), dùng `cppwinrt.exe` có sẵn trong Windows SDK.
- Ứng dụng không đóng gói (unpackaged) và phụ thuộc framework; DLL bootstrap tìm Windows App Runtime lúc khởi động.

## Cài đặt

Sau khi build:

```bat
install.bat
```

Script sẽ xin quyền Administrator rồi:

- chép chương trình vào `%ProgramFiles%\AppNetBlocker`,
- tạo lối tắt trong Start Menu,
- đăng ký mục trong **Settings → Apps → Installed apps**.

Cài vào `Program Files` là có chủ đích: tác vụ *chạy cùng Windows* chạy với quyền cao, nên file exe mà nó trỏ tới không
nên nằm ở nơi người dùng thường ghi được.

Để gỡ, dùng **Installed apps** hoặc chạy `uninstall.ps1` trong thư mục cài đặt. Gỡ cài đặt sẽ xoá toàn bộ filter, tác vụ
khởi động, lối tắt, cấu hình và file chương trình.

## Sử dụng

1. Mở AppNetBlocker, chọn **Chặn một ứng dụng** để chọn ứng dụng đang chạy, hoặc **Duyệt file .exe**.
2. Chọn luật trong danh sách để chỉnh hướng chặn, tuỳ chọn localhost và cách xử lý tiến trình con.
3. Dùng công tắc ở mỗi dòng để bật/tắt luật mà không cần xoá.

Nút đóng cửa sổ thu ứng dụng về khay hệ thống. **Thoát** (trong cửa sổ hoặc menu ở khay) mới tắt hẳn.

### Dòng lệnh

| Tham số | Tác dụng |
|---------|----------|
| `--tray` | Khởi động ẩn ở khay. |
| `--config <file>` | Dùng file cấu hình khác. Phiên bản này chạy song song với phiên bản thường. |
| `--cleanup` | Gỡ mọi filter, provider/sublayer WFP và tác vụ khởi động, rồi thoát. |
| `--quiet` | Dùng kèm `--cleanup`: không hiện hộp thông báo. |

Cấu hình lưu ở `%ProgramData%\AppNetBlocker\config.ini`.

## Cấu trúc dự án

```
src/
  main.cpp       Giao diện WinUI 3, khay hệ thống, xử lý lệnh
  wfp.cpp        Windows Filtering Platform: provider, sublayer, filter
  tracker.cpp    Phát hiện tiến trình con (ETW + quét tiến trình)
  config.cpp     File cấu hình
  common.h       Mô hình dữ liệu và khai báo dùng chung
res/             Icon, mẫu manifest, tài nguyên phiên bản
installer/       Script cài đặt / gỡ cài đặt
test/            Script kiểm thử và chương trình phụ trợ
third_party/     Metadata, header và bootstrapper của Windows App SDK
```

## Kiểm thử

Dự án chưa có CI tự động. Có hai script PowerShell kiểm thử trên bản build thật; cả hai phải chạy **bằng quyền
Administrator**, dùng bản sao `curl.exe` / `cmd.exe` trong `%TEMP%` và tự dọn sau khi xong.

| Script | Nội dung |
|--------|----------|
| `test\smoke-test.ps1` | Hướng chặn, exe con, luật bền vững và `--cleanup`, điều khiển qua file cấu hình. |
| `test\gui-test.ps1` | Bấm các điều khiển thật bằng UI Automation và kiểm tra tác động lên kết nối thật. |

`gui-test.ps1` cần hai chương trình phụ trợ được build trước vào `%TEMP%\AppNetBlockerTest\bin`; lệnh `cl` ghi ở đầu
[`test/listen.c`](test/listen.c) và [`test/quick.c`](test/quick.c).

Đừng chạy test khi phiên bản thật đang có luật bạn cần giữ: test dùng chung provider WFP và sẽ xoá các filter của nó.

## Đóng góp

Hoan nghênh issue và pull request. Một số hướng hữu ích:

- driver callout ở kernel mode để chặn đúng theo từng tiến trình,
- bản địa hoá giao diện (ưu tiên tiếng Anh),
- ghi nhớ kích thước và vị trí cửa sổ,
- bộ cài đóng gói và bản phát hành có chữ ký.

Xin giữ thay đổi gọn, mô tả cách bạn đã kiểm thử và nêu rõ phần chưa kiểm thử được.

## Thành phần bên thứ ba

[`third_party/windowsappsdk`](third_party/windowsappsdk) chứa file từ Microsoft Windows App SDK 1.7 và WebView2 SDK
(metadata, header, thư viện và DLL bootstrap). Chúng thuộc bản quyền Microsoft Corporation và được phân phối theo điều
khoản của Microsoft, kèm trong `LICENSE.txt` và `LICENSE-WebView2.txt` ở thư mục đó — không theo giấy phép của dự án này.

## Giấy phép

Mã nguồn của AppNetBlocker được phát hành theo [giấy phép MIT](LICENSE).
