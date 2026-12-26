# Millenn1um Preview Optimizer v0.2 — централно превю

## Инсталиране след успешна компилация
1. Изключи OBS напълно. Запази копие на работещата v0.1 DLL **извън** OBS plugin папката.
2. От артефакта копирай `obs-plugins/64bit/millenn1um-preview-optimizer.dll` в
   `C:\Program Files\obs-studio\obs-plugins\64bit\` (или съответната твоя инсталация).
   Замени единствено DLL на Preview Optimizer. Не оставяй две DLL копия в OBS plugin папката.
3. Стартирай OBS. Docks → **Millenn1um Preview Optimizer**.
4. Избери 15 FPS и 640×360 като начало, натисни Apply resolution, после **Replace native preview**.
   Оптимизираното превю трябва да се появи в центъра на OBS, не в dock-а.
5. Затвори settings dock-а. Оптимизираното превю остава активно.
6. За редактиране: десен бутон на централното превю → **Switch to native preview (edit sources)**.
   Или Tools → Preview Optimizer. Можеш да се върнеш към оптимизираното по всяко време.
7. Restore optimized preview on startup запомня последния режим след изрично активиране.

## Ограничения
Показва Program output, но не е native редактор на източници. Излез от Studio Mode преди активиране.
Проверено спрямо структурата на OBS 33.0.3; първо тествай локално.
Не променя глобални FPS, резолюция, записи, стриймове, HAGS или overlay-и.
Първата компилация и runtime тест на v0.2 са необходими преди стрийм.

## Връщане назад
Ако има проблем, затвори OBS, замени единствено DLL с архивираното v0.1 копие или я премахни.
Ако native preview остане изключено, натисни Enable Preview в OBS.
