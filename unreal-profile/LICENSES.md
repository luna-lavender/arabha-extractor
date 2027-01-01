# الرخص والنسبة — ملف تعريف Unreal

كود هذه الوحدة (`arabha_unreal.py`) أصلي، مكتوب من مواصفة صيغتي `.locres`
و`.pak` العامة، ولم يُنسخ من أي أداة خارجية. الأدوات التالية مراجع بحثية
ومرشحة للاستعمال على جهاز اللاعب عند الحاجة، مع نسبتها لأصحابها:

| الأداة | الرخصة | الاستعمال المرشح |
|---|---|---|
| [efonte/ue-localization-tools](https://github.com/efonte/ue-localization-tools) | MIT | مرجع فك/تركيب locres وربط u4pak |
| [SolicenTEAM/UEExtractor](https://github.com/SolicenTEAM/UEExtractor) | MIT | استخراج نصوص pak/utoc وDataTable/StringTable على جهاز اللاعب |
| [FabianFG/CUE4Parse](https://github.com/FabianFG/CUE4Parse) | Apache-2.0 | قراءة pak/IoStore الحديث والمشفر (مكتبة UEExtractor) |
| [panzi/u4pak](https://github.com/panzi/u4pak) | BSD (Mathias Panzenböck) | pak قديم غير مشفر |
| [trumank/repak](https://github.com/trumank/repak) | MIT/Apache-2.0 | قراءة/كتابة pak حديث |
| [trumank/retoc](https://github.com/trumank/retoc) | MIT | IoStore ‏(.utoc/.ucas) |

قواعد ثابتة:
- أي كود يُؤخذ مستقبلًا من أداة أعلاه يدخل مع نص رخصته ونسبة صاحبه.
- مفتاح AES أو `.usmap` إن احتاجته لعبة يأتي من نسخة اللاعب القانونية فقط،
  ولا يُوزع ولا يُرفع.
- لا تُوزع ملفات لعبة أو نصوصها الأصلية؛ الرقعة تحمل الترجمة العربية فقط.
- عرّبها مجانية للجميع، فلا تعارض مع رخص MIT/BSD/Apache-2.0.
