Bluetooth-компаньон NecRadio (второй ESP32, НЕ S3).

NecRadioBT.merged.bin — готовая прошивка, собрана из NecRadio Universal\NecRadioBT\NecRadioBT.ino
(Arduino core esp32 3.3.3, плата ESP32 Dev Module, 4 MB, Partition: Minimal SPIFFS).
Прошивальщик (Прошить.bat -> "BT-компаньон") пишет её целиком с адреса 0x0.

Если NecRadioBT.ino изменится — пересобрать в NecRadio Universal и заменить этот файл
(firmware\_build_bt\NecRadioBT.ino.merged.bin).
