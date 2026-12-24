## Android 12 port (this branch)

**All of the work on the Android 12 port was done by Claude** (Anthropic's AI model, running in
Claude Code): code, debugging, tests and documentation. taurzon5 directed it and provided and tested
on the tablet. Based on the trees of
[Lost-Entrepreneur439](https://github.com/Lost-Entrepreneur439) and
[Exynos3475](https://github.com/Exynos3475). The kernel's eBPF support started from
[acroreiser's 3.10 backport](https://github.com/acroreiser/android_kernel_lenovo_a6010).

Work in progress: this version has never been built into a ROM. An earlier Android 12 build, with another
kernel, booted on the SM-T377W. Use it with the `lineage-19.1` branch of
[android_kernel_samsung_exynos3475](https://github.com/taurzon5/android_kernel_samsung_exynos3475).
Each change is also available on its own as a `fix/*` or `feature/*` branch.

Everything that was changed and why, what was tested and what is left: [CLAUDE_SUMMARY.md](CLAUDE_SUMMARY.md).
