# Векторы движения: доработка после видео 2026-09-26

Исходный материал: `video_2026-09-26_04-19-53.mp4`, FSR 3.1 Performance,
рендер 960×540 → вывод 1920×1080, и `out/dev/t71.log`.
Это описание текущих изменений рабочего дерева, а не подтверждение качества в игре.

Общий проход для всех G-buffer draws оказался слишком дорогим: Performance работал примерно
при 49 FPS с ним и 77–78 FPS без него. Теперь векторы объектов включены по умолчанию только
для шейдеров с буфером позы/костей (размер 640–16384 байт, кроме общего буфера сцены
864 байта; шаг 16 байт). В пробном запуске с более узким порогом 1024 байта
это сократило число обработанных draws примерно до 140 за кадр, устранило переполнение
истории и дало около 81–87 FPS. Остальные draws сохраняют дешёвые векторы камеры.
`BB_OBJECT_MOTION=0` выключает всю функцию, `BB_OBJECT_MOTION_ALL=1` возвращает общий
проход для A/B. Альфа-канал вспомогательной цели хранит глубину: если поздний обычный
draw перекрыл объект, его вектор не используется. Качество персонажа и оружия в движении
после выборки ещё нужно проверить визуально.

## Что обнаружено

- В конце исходного лога за 600 кадров: 257400 G-buffer draws, 256200 объявлены
  движущимися, только 30000 получили предыдущие позиции (~11,7% всех draws).
  Это покрытие отрисовок, не процент пикселей. Причина каждого пропуска старым
  счётчиком не различалась.
- Под историю резервировался размер целого vertex buffer, умноженный на число
  экземпляров **вместе с firstInstance**. Для подмешей общих буферов это лишние
  позиции; бюджет составлял 2097152 позиции на кадр.
- История не имела отдельного барьера между записями/чтениями vertex shaders;
  переиспользование кольца host-параметров не ожидало GPU.
- Выключенные записи всех вершин направлялись в один scratch-элемент.
- `CameraMotion::OnDisplayPass` сбрасывал Depth() перед расчётом jitter phases:
  Performance получал 8 фаз вместо 32. В восстановлении позиции из глубины
  также не учитывался сдвиг viewport.

## Изменения

- Диапазон истории определяется min/max фактических индексов с учётом baseVertex
  и primitive restart. FirstInstance вычитается в шейдере, а не расходует память.
- Сохраняются все подходящие прямые G-buffer draws, начиная с первого появления.
  Эвристика изменения констант удалена: она считала движущимися почти все draws
  и пропускала начало движения. Чтение возможно только при совпадении с прошлым кадром.
- Ключ включает все описания vertex streams, шейдер, адрес и хеш содержимого
  индексов, диапазон вершин, экземпляры и номер среди одинаковых draws.
  Смена топологии или пропуск кадра сбрасывает соответствующую историю.
- Бюджет — 4194304 позиции/кадр; два массива вместе занимают 128 МиБ вместо 64 МиБ.
  При нехватке памяти остаются векторы камеры. Лог отдельно показывает сохранения,
  совпадения, отсутствие истории, нехватку памяти и недопустимые диапазоны.
- Добавлены vertex-to-vertex barriers, ожидание GPU перед повторным использованием
  host-параметров, coherent host memory и независимый учёт layout изображения движения.
  Повторное чтение изображения не стирает признак наличия векторов.
- Выключенные обращения обходятся ветвлением. Для повторных invocation одной
  индексированной вершины используются атомарные записи компонентов позиции.
  Позиции за камерой и нечисловые/бесконечные векторы не используются.
- Performance получает 32 фазы jitter после создания FSR context. Векторы камеры
  восстанавливаются из unjittered координат; векторы объектов уже получались
  из clip positions до сдвига viewport.

## Проверки

Сборка и CPU-тесты:

```bash
cd native_probe
nix-shell shell.nix --run 'bash build.sh && ninja -C out/gpu motion-history-test motion-shader-test && out/gpu/motion-history-test && out/gpu/motion-shader-test out/motion-shaders'
```

`test_motion_history.cpp` проверяет диапазоны u16/u32, restart, отрицательный baseVertex,
firstInstance, повторные draws, смену топологии, пропущенный кадр, исчерпание бюджета,
переполнение и число фаз. Также пройден запуск с AddressSanitizer/UBSan.

`test_motion_shaders.cpp` использует настоящий SPIR-V backend и создаёт VS/PS с
векторами и без них. Все четыре результата прошли `spirv-val --target-env vulkan1.3`.
Для повторения нужен `spirv-val` из SPIRV-Tools:

```bash
for shader in out/motion-shaders/*.spv; do
    spirv-val --target-env vulkan1.3 "$shader" || exit
done
```

Логи сборки/тестов: `out/dev/motion-validation.log`. Доступа к `/dev/dri` в среде
проверки нет: качество на RX 7800 XT, FPS и процент покрытия после изменений
ещё не проверены. Успешная валидация SPIR-V не доказывает правильность картинки.

## Следующий запуск в игре

Из `game_files`:

```bash
BB_FRAME_STATS=1 BB_TOGGLE_FILE=out/dev/motion-toggles bash native_probe/run.sh 2>&1 | tee native_probe/out/dev/motion-run.log
```

Бит 29 во временном toggle-файле выключает только запись истории. Для корректного
сравнения производительности надо запускать игру с `BB_OBJECT_MOTION=0` и без него:
выбор пайплайна и дополнительная цель задаются при старте процесса.
После переключения дать FSR несколько кадров на обновление истории.
Сравнивать одну сцену: персонаж/оружие при беге, поворот камеры, бой, неподвижная камера.
Через ~600 кадров проверить `Object motion:`: `with history`, `capacity skips`, `unmatched`.

Оставшиеся ограничения: одинаковые меши сопоставляются по порядку draws, который
может меняться при отсечении объектов; смена адресов динамических vertex buffers
теряет совпадение. Indirect draws, tessellation/geometry shaders, MSAA и проходы
вне G-buffer остаются на векторах камеры. Прозрачность/частицы, мыльный UI и перенос
масштабирования на уровень рендерера этим изменением не решены. Стоимость сканирования
индексов и атомарных записей нужно измерить на реальном запуске.

## 29 сентября: оружие и маленькие скелеты (гостинг пилы-вертушки)

Видео `video_2026-09-29_23-08-26.mp4`: персонаж стоит, диск пилы вращается и оставляет
шлейф. Лог `BB_MOTION_SELECT_LOG=1` показал причину: второй буфер вершинного шейдера —
палитра костей по 48 байт (3x4), и у оружия/реквизита она 96–384 байта (2–8 костей).
Правило «от 640 байт» такие отрисовки не включало, диск получал только векторы камеры,
то есть для FSR был неподвижным.

Изменения:

- `Motion::ClassifyBuffer` (`motion_history.h`): 864 — сцена, ≥640 — скелет персонажа,
  96..639 кратно 48 — маленький скелет. Пайплайны с любым скелетом получают вариант
  с векторами.
- Маленьких скелетов около тысячи на кадр, большинство — статичные части карты.
  Поэтому они «гейтятся»: хеш палитры сравнивается с прошлым кадром по дешёвому
  ключу (`History::Moving`) до сканирования индексов. Совпала — вектор камеры точен,
  ничего не пишется. Изменилась — позиции сохраняются, со следующего кадра вектор
  объекта. Хеш с буфером 416 байт не подходит: он меняется вместе с камерой почти у всех
  (проверено: переполнение истории и падение FPS до ~40).
- Меню: «Показать векторы движения (отладка)». Красный/зелёный — |x|/|y|, синий —
  пиксель получил вектор объекта. `BB_MOTION_SELECT_LOG=1` печатает шейдеры G-buffer
  с размерами буферов и решением.

Замер `out/motion-gated.log`: ~225 сохранённых отрисовок и ~600 «неподвижных» на кадр,
без переполнения, 58–80 FPS в игровых сценах. Визуально исчезновение шлейфа
на пиле ещё нужно подтвердить.

## Лица персонажей (issue #42, 0.8.3)

С генерацией кадров лицо игрока двоилось, когда персонаж бежит на камеру. Причина: кожа лица
(вершинный шейдер с палитрой 384 байта, 8 лицевых костей) проходит как «малый скелет» и
гейтится по хешу палитры. В палитре только мимика; движение головы лежит в первых трёх строках
буфера констант модели (416 байт): это мировая матрица 3x4, от камеры она не зависит и у
статичной геометрии постоянна. Палитра не менялась, лицо считалось неподвижным и получало
вектор камеры, хотя тело рядом имело вектор объекта: при беге на отъезжающую камеру лицо стоит
на экране, а вектор камеры «двигал» его как землю.

- Гейт теперь хеширует палитру и первые 48 байт констант модели (`Motion::world_gate`). Весь
  буфер по-прежнему не хешируется (он меняется с камерой). Заодно свои векторы получают оружие
  и другие жёсткие части на кости.
- Внутренние части лица (глаза, рот) рисует шейдер с общей палитрой 49152 байта (1024 матрицы,
  по экземпляру на персонажа). Размер больше 16384 раньше отбрасывался; теперь это скелет
  (`Motion::IsSharedPalette`), и такой пакет сохраняет историю и при генерации кадров, где
  остальные инстансные пакеты получают вектор камеры.
- `BB_OBJECT_MOTION_FACE=0` выключает оба изменения.

Диагностика (всё выключено по умолчанию): `BB_OBJECT_MOTION_LOG=1` (каждые 120 кадров четыре
кадра подряд: отрисовки с векторами и их результат; `BB_OBJECT_MOTION_LOG_MESH=<число индексов>`
печатает константы модели), `BB_OBJECT_MOTION_DEBUG=1` (в буфер векторов вместо вектора пишется
код: 100 вектор объекта, 200 пиксель не записан, 300 записан без истории, 400 перекрыт более
поздней отрисовкой), `BB_FG_CAPTURE_TRIGGER=<файл>` (дамп кадра генерации по файлу-триггеру,
много раз за сессию). Сценарий: `python tools/mp/fg_ghost_probe.py --root <папка>` (бег на
камеру, дампы, PNG; `--pick` находит шейдер, рисующий область `--crop`).

## Packed target (22 Dec 2026, after lapothecary/bloodborne-pc-vulkan dc61966d9)

The attachment is RG32UI, 8 bytes a pixel instead of 16: `r` = `packHalf2x16(vector)`, `g` = the bits of the
depth, -1 = never written, -2 = written without a usable vector (`BB_OBJECT_MOTION_DEBUG` codes 200 and 300).
The pixel shader makes the test the readers made (valid > 0.99, finite). Every reader goes through
`host_shaders/object_motion.glsl`, which also reads the RGBA32F target of `BB_OBJECT_MOTION_PACKED=0` (through an
RGBA32UI view), so no compute shader is built twice.

- **Precision:** the vector ends in the upscaler's RG16F image with either format, so it is rounded once as before,
  only earlier; a half float stored again does not change. Worst error (rounded to nearest / cut): 0.00024 / 0.0005
  pixels below 1 pixel a frame, 0.004 / 0.008 below 16, 0.03 / 0.06 below 128, 0.5 / 1 below 2048, 1 / 2 up to 3840
  (`motion-target-test`; both formats through the shader: `camera-motion-test`). The ray traced bounce read
  the 32-bit vector itself and now gets the half float.
- **The depth keeps all 32 bits:** the compose pass accepts a vector within 2e-7 of the scene depth, about three
  float steps near the far plane; no 16- or 24-bit depth would do.
- **Caches and the shader catalog:** the format is not in the shader's specialization but in its binary version
  (10), and a stored pipeline key is turned to the running format when read. The recompile after an engine change
  and the catalog seed therefore carry old records over.

### Stores and barriers (same upstream commit)

- **One plain 16-byte store per vertex** instead of four device-scope atomic exchanges
  (`BB_OBJECT_MOTION_PLAIN_STORES=0`: the atomics). `Motion::History::Prepare` gives every draw its own range and
  every vertex of every instance has its own element in it, so only repeated invocations of one vertex can write the
  same element, with the same bits; the first read comes a frame later behind the vertex-to-vertex barrier of
  `OnFrameStart`. Formally still a data race in the Vulkan memory model (it exempts only atomics); the ray traced
  lighting's position capture has always stored this way. Binary versions 11 (motion) and 12 (motion and capture).
- **Barriers on the target** wait for its last use only (`motion_target.h`, `BB_OBJECT_MOTION_NARROW_BARRIERS=0`: all
  commands): attachment output before a compute read, compute and copies before it is drawn into again. The upscaler's
  own images beside it still wait for all commands, so little is expected of this part alone.
