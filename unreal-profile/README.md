# ملف تعريف Unreal لعرّبها (محلي، قيد الاختبار)

وحدة أصلية تعمل على جهاز اللاعب فقط: تستخرج `.locres` وجداول النصوص إلى CSV،
وترجع ترجمة CSV إلى `.locres` عربي بنفس بنية الأصل لرقعة صغيرة.
لا نشر ولا رفع خارجي من هذه الوحدة، ولا تُوزع ملفات لعبة أو أصولها.

## ما يعمل الآن (مختبر بملفات مصنوعة محليًا)
- فك `.locres` بإصداراته الأربعة (Legacy/Compact/Optimized/CityHash64) إلى CSV:
  `namespace,key,source,translation` مع حماية المتغيرات كما هي في النص.
- تركيب `.locres` من CSV مترجم بنفس الإصدار والترتيب وبصمات namespace/key/source
  الأصلية، فبحث اللعبة عن النص يبقى كما هو.
- قراءة فهرس `.pak` قديم (v3–v9) غير مشفر، واستخراج ملفات `.locres` فقط
  (بلا ضغط أو zlib)، ورفض المشفر صراحة.
- مسح مجلد لعبة وتقرير: locres مكشوفة، pak، وIoStore (.utoc/.ucas).

## الأوامر
```
python3 arabha_unreal.py scan <مجلد اللعبة>
python3 arabha_unreal.py decode Game.locres texts.csv
python3 arabha_unreal.py encode Game.locres texts.csv Game-ar.locres
python3 arabha_unreal.py pak-list pakchunk0.pak
python3 arabha_unreal.py pak-extract-locres pakchunk0.pak out/
python3 tests/test_unreal.py
```

## حدود صريحة — لا دعم معلن قبل لعبة حقيقية
- `.pak` حديث (v10+ PathHash) أو مشفر AES أو مضغوط Oodle/LZ4: لا يُفتح هنا.
- IoStore `.utoc/.ucas` (ZenLoader): لا يُفتح هنا؛ يحتاج CUE4Parse/retoc على
  جهاز اللاعب، وربما ملف `.usmap` ومفتاح AES من نسخته.
- نصوص DataTable/StringTable داخل `.uasset` والخطوط واللوحات المصورة: مرحلة لاحقة.
- تركيب الرقعة داخل اللعبة (pak صغير إضافي أو مجلد Localization/ar) لم يُختبر بعد.

## ما يلزم لاختبار لعبة Unreal حقيقية عند bksc
1. لعبة Unreal فردية يملكها، بلا حماية لعب جماعي/Anti-cheat (مثل الديمو المرفوعة).
2. تشغيل `scan` على مجلدها وإرسال التقرير (أسماء الملفات فقط، بلا ملفات لعبة).
3. إن ظهر `.locres` مكشوف أو pak قديم غير مشفر: فكّه هنا والتحقق من عدد النصوص.
4. إن كان pak حديثًا/مشفرًا أو IoStore: تجربة UEExtractor/CUE4Parse على جهازه
   لاستخراج `.locres` فقط، ثم فكّه وتركيبه بهذه الوحدة ومقارنة البنية.
5. ترجمة عينة صغيرة، تركيب رقعة، تشغيل اللعبة وفحص: القوائم، الإعدادات،
   اللعب، الخط العربي والتشكيل وRTL، ثم الإزالة والرجوع للأصل.
6. لا يُعلن دعم Unreal في عرّبها إلا بعد نجاح الخطوات كلها بلعبة حقيقية.

الرخص والنسبة في LICENSES.md.
