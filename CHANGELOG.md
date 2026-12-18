# Changelog

## [0.3.0](https://github.com/CallMeQwerty/Qwerty-OS/compare/v0.2.0...v0.3.0) (2026-12-18)


### Features

* **gui:** add a widget toolkit and rebuild System and Welcome with it ([#93](https://github.com/CallMeQwerty/Qwerty-OS/issues/93)) ([8b582b0](https://github.com/CallMeQwerty/Qwerty-OS/commit/8b582b00719d234f2104e88f7985a68a0baa8bf7bf6d6dbf6f37ce07154d256f)), refs [#8](https://github.com/CallMeQwerty/Qwerty-OS/issues/8)
* **gui:** add desktop wallpapers ([#91](https://github.com/CallMeQwerty/Qwerty-OS/issues/91)) ([35be925](https://github.com/CallMeQwerty/Qwerty-OS/commit/35be92520642edbc3646015e9aafb2abcb621d10b9dcf36caa57a804436cbb61)), refs [#12](https://github.com/CallMeQwerty/Qwerty-OS/issues/12)


### Bug Fixes

* **kernel:** let the paging self-test pass with 4 MiB of RAM ([#86](https://github.com/CallMeQwerty/Qwerty-OS/issues/86)) ([70620a7](https://github.com/CallMeQwerty/Qwerty-OS/commit/70620a724b9b41dd1b9e692aa98f162e5ce258e5ae4905c96f34d8b6cc359e15)), refs [#79](https://github.com/CallMeQwerty/Qwerty-OS/issues/79)
* **kernel:** trim the heap before heaptest compares its size ([#87](https://github.com/CallMeQwerty/Qwerty-OS/issues/87)) ([2630e16](https://github.com/CallMeQwerty/Qwerty-OS/commit/2630e16c3a241e6b26f63dd33e9ea34be44fa49aa21dfd48e79e26f8d51a682e)), refs [#81](https://github.com/CallMeQwerty/Qwerty-OS/issues/81)


### Documentation

* record the decisions after v0.2.0 ([#83](https://github.com/CallMeQwerty/Qwerty-OS/issues/83)) ([56ac353](https://github.com/CallMeQwerty/Qwerty-OS/commit/56ac3535fd340699f655084a34b7e3efbc41d4f5ccfd011230ab6d4a548226c6))
* warn about GitHub closing keywords in CLAUDE.md ([#89](https://github.com/CallMeQwerty/Qwerty-OS/issues/89)) ([04275d5](https://github.com/CallMeQwerty/Qwerty-OS/commit/04275d5d17ef4dbba91bbfdf8858df8b3542c62fa0b959cc33014dc19ad884a9))


### Code Refactoring

* **gui:** split the desktop into window manager, taskbar and apps ([#90](https://github.com/CallMeQwerty/Qwerty-OS/issues/90)) ([f4f7e57](https://github.com/CallMeQwerty/Qwerty-OS/commit/f4f7e5751c025fb7b9b58442ae781c320b07bcd7a315c37140f423f6523fec79))

## [0.2.0](https://github.com/CallMeQwerty/Qwerty-OS/compare/v0.1.0...v0.2.0) (2026-12-18)


### Features

* **gui:** add light and dark themes with accent colors ([#71](https://github.com/CallMeQwerty/Qwerty-OS/issues/71)) ([47ad1b9](https://github.com/CallMeQwerty/Qwerty-OS/commit/47ad1b92be5531c2ec42ec00807f3f9ba65bc0aaf48ea3e7bde43de3ac120eed)), refs [#7](https://github.com/CallMeQwerty/Qwerty-OS/issues/7)
* **kernel:** add a kernel heap ([#77](https://github.com/CallMeQwerty/Qwerty-OS/issues/77)) ([a55f971](https://github.com/CallMeQwerty/Qwerty-OS/commit/a55f97153d7a5d292aa6d18e0f8e9383e0f86aef03d31e074f6cc93b39f5bcad)), refs [#5](https://github.com/CallMeQwerty/Qwerty-OS/issues/5) [#78](https://github.com/CallMeQwerty/Qwerty-OS/issues/78)
* **kernel:** add a power module for reboot and power-off ([#73](https://github.com/CallMeQwerty/Qwerty-OS/issues/73)) ([8074f86](https://github.com/CallMeQwerty/Qwerty-OS/commit/8074f863b1ab7de37057db6595b0727e0e17f2cdd5ce7789895883943da1a998)), refs [#50](https://github.com/CallMeQwerty/Qwerty-OS/issues/50)
* **kernel:** add memory statistics ([#80](https://github.com/CallMeQwerty/Qwerty-OS/issues/80)) ([3444933](https://github.com/CallMeQwerty/Qwerty-OS/commit/344493376d2dbdc38900575630ae1495e5a66060341a0254269a8324abd2b5cd)), refs [#6](https://github.com/CallMeQwerty/Qwerty-OS/issues/6)
* **kernel:** add physical page frame allocator ([#72](https://github.com/CallMeQwerty/Qwerty-OS/issues/72)) ([d1806c9](https://github.com/CallMeQwerty/Qwerty-OS/commit/d1806c95bdadace71ef2ea09cb0181f760326ea2503a0e0a4af03c1a46c47911)), refs [#3](https://github.com/CallMeQwerty/Qwerty-OS/issues/3)
* **kernel:** turn on paging with identity-mapped RAM ([#75](https://github.com/CallMeQwerty/Qwerty-OS/issues/75)) ([3ef73c3](https://github.com/CallMeQwerty/Qwerty-OS/commit/3ef73c3e2826abbea6f6aed2d0dc53508372a5f397f9c9b0880737bf59c988ed)), refs [#4](https://github.com/CallMeQwerty/Qwerty-OS/issues/4)


### Bug Fixes

* **gui:** raise text contrast to WCAG AA ([#74](https://github.com/CallMeQwerty/Qwerty-OS/issues/74)) ([6111806](https://github.com/CallMeQwerty/Qwerty-OS/commit/611180672750d3bd2d5022c191c6c8b0b5f5641840b7899a42c5b8a967122e13)), refs [#58](https://github.com/CallMeQwerty/Qwerty-OS/issues/58)


### Documentation

* explain how to merge the release PR ([#59](https://github.com/CallMeQwerty/Qwerty-OS/issues/59)) ([579e38a](https://github.com/CallMeQwerty/Qwerty-OS/commit/579e38ac3b5dfaba6eec2861f3647e133fb6d9d3d60cc4bbfbfea69bec4db028))
* record the v0.2.0 plan and the roadmap decisions ([#68](https://github.com/CallMeQwerty/Qwerty-OS/issues/68)) ([a56b7a8](https://github.com/CallMeQwerty/Qwerty-OS/commit/a56b7a8ae333f1364d4f7ea9ef75b6b4ebde47593ade5649056a2c7e8c989f6a))


### Code Refactoring

* **kernel:** add interrupt helpers to arch/x86/cpu.h ([#69](https://github.com/CallMeQwerty/Qwerty-OS/issues/69)) ([14d91cf](https://github.com/CallMeQwerty/Qwerty-OS/commit/14d91cf77f83199a55e4dbdf750921f7a7858dce2b113bb7df38061a6bbcd1d4)), refs [#49](https://github.com/CallMeQwerty/Qwerty-OS/issues/49)

## 0.1.0 (2026-12-17)


### Features

* add Qwerty OS kernel baseline ([#1](https://github.com/CallMeQwerty/Qwerty-OS/issues/1)) ([63d4b8d](https://github.com/CallMeQwerty/Qwerty-OS/commit/63d4b8d79844121c4e60b8b4e64456af6b95bf2d15a58206d260edf466b622b7))


### Documentation

* add architecture and build guides ([#52](https://github.com/CallMeQwerty/Qwerty-OS/issues/52)) ([2b87507](https://github.com/CallMeQwerty/Qwerty-OS/commit/2b875078dec7a3e4936c78f0202c73c94d472c810bda358b7b6fd49da143c9b1))
* add contributing guide and security policy ([#47](https://github.com/CallMeQwerty/Qwerty-OS/issues/47)) ([3609b7a](https://github.com/CallMeQwerty/Qwerty-OS/commit/3609b7a0469bced6935931d13c598383af06f5fc6958571247f6bfd2739a943c))
* add roadmap ([#54](https://github.com/CallMeQwerty/Qwerty-OS/issues/54)) ([471129f](https://github.com/CallMeQwerty/Qwerty-OS/commit/471129f6929f22a0e929857ce347a1983826e9fddb4e5a88ff7e36d91b797f51))
* add UI design guidelines ([#55](https://github.com/CallMeQwerty/Qwerty-OS/issues/55)) ([c49a3be](https://github.com/CallMeQwerty/Qwerty-OS/commit/c49a3bed54a7ad89772aaadd83f28b07c846bd29453be0a52335b6453567e354)), refs [#7](https://github.com/CallMeQwerty/Qwerty-OS/issues/7) [#8](https://github.com/CallMeQwerty/Qwerty-OS/issues/8)
* rewrite README ([#51](https://github.com/CallMeQwerty/Qwerty-OS/issues/51)) ([36c1b97](https://github.com/CallMeQwerty/Qwerty-OS/commit/36c1b979a5fe9d5593b8e443f3b11262a7351e3df6e5e126a1021384409d90c4))


### Code Refactoring

* **gui:** move colors and metrics into a theme ([#57](https://github.com/CallMeQwerty/Qwerty-OS/issues/57)) ([253d467](https://github.com/CallMeQwerty/Qwerty-OS/commit/253d467ed84107cada39cf19b0fb7ad648406389f445694f4dab94232d47947f)), refs [#7](https://github.com/CallMeQwerty/Qwerty-OS/issues/7)
* organize source tree by subsystem ([#48](https://github.com/CallMeQwerty/Qwerty-OS/issues/48)) ([c477001](https://github.com/CallMeQwerty/Qwerty-OS/commit/c477001c8e49a7d6dae1394caef3fafe622871cb9dea1800c4ba4f4b3dba4c41))
