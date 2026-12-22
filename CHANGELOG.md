# Changelog

## [0.4.0](https://github.com/CallMeQwerty/Qwerty-OS/compare/v0.3.0...v0.4.0) (2026-12-22)


### Features

* **apps:** add a file manager ([#124](https://github.com/CallMeQwerty/Qwerty-OS/issues/124)) ([a77760b](https://github.com/CallMeQwerty/Qwerty-OS/commit/a77760b9c61f68e34acf030cd141e0b029a62780a32639bebe2894b339b5fd79))
* **apps:** add a text editor ([#131](https://github.com/CallMeQwerty/Qwerty-OS/issues/131)) ([3f3fb43](https://github.com/CallMeQwerty/Qwerty-OS/commit/3f3fb438389b3a4ff7c71e86d55275badafe91448a0b1204bf5c499c5b719887)), refs [#19](https://github.com/CallMeQwerty/Qwerty-OS/issues/19) [#18](https://github.com/CallMeQwerty/Qwerty-OS/issues/18)
* **drivers:** read and write IDE disks ([#118](https://github.com/CallMeQwerty/Qwerty-OS/issues/118)) ([7909189](https://github.com/CallMeQwerty/Qwerty-OS/commit/7909189554c4d6e17900416f60b01ba614a4805c3950d475a558aee16f49335b)), refs [#15](https://github.com/CallMeQwerty/Qwerty-OS/issues/15)
* **drivers:** report page keys, and shift and ctrl with the arrows ([#125](https://github.com/CallMeQwerty/Qwerty-OS/issues/125)) ([7b167ac](https://github.com/CallMeQwerty/Qwerty-OS/commit/7b167ac82b48d7117eedd8f5cb3d9c09ca30fc899dd68bc82f592065b1923e49))
* **fs:** add a virtual file system and an in-memory file system ([#116](https://github.com/CallMeQwerty/Qwerty-OS/issues/116)) ([a287813](https://github.com/CallMeQwerty/Qwerty-OS/commit/a2878134728fe8e6724f9e225f5fc644973bafcee45bf94d3a05d88b75dfefbd))
* **fs:** read and write FAT32 disks ([#123](https://github.com/CallMeQwerty/Qwerty-OS/issues/123)) ([fea005e](https://github.com/CallMeQwerty/Qwerty-OS/commit/fea005e8934105e565aa94209687527e2e43326d43201189cfb10be577d957f9)), refs [#16](https://github.com/CallMeQwerty/Qwerty-OS/issues/16) [#13](https://github.com/CallMeQwerty/Qwerty-OS/issues/13)
* **fs:** unpack an initial file system at boot ([#119](https://github.com/CallMeQwerty/Qwerty-OS/issues/119)) ([28332eb](https://github.com/CallMeQwerty/Qwerty-OS/commit/28332ebd4978b2f792db57ae780041a695ebb93a0f0508871f507c1c988c6d71)), refs [#14](https://github.com/CallMeQwerty/Qwerty-OS/issues/14)
* **gui:** change the screen resolution in Settings ([#129](https://github.com/CallMeQwerty/Qwerty-OS/issues/129)) ([5ee0ad2](https://github.com/CallMeQwerty/Qwerty-OS/commit/5ee0ad2cdfa2501d9b9356e3e6744a68a998bf4dcb73e1e35ff18fdb7c55f607)), refs [#102](https://github.com/CallMeQwerty/Qwerty-OS/issues/102) [#103](https://github.com/CallMeQwerty/Qwerty-OS/issues/103)
* **gui:** open only Terminal and Welcome at boot ([#126](https://github.com/CallMeQwerty/Qwerty-OS/issues/126)) ([68abde3](https://github.com/CallMeQwerty/Qwerty-OS/commit/68abde35c85f82e88ba9323c0859949ea6db7e9c0154c32f290788b44c18c84c)), refs [#109](https://github.com/CallMeQwerty/Qwerty-OS/issues/109)
* **gui:** open the start menu from the keyboard ([#115](https://github.com/CallMeQwerty/Qwerty-OS/issues/115)) ([2a2cf0c](https://github.com/CallMeQwerty/Qwerty-OS/commit/2a2cf0c76daea8180b805738d1468addf57e93764c6cd75943ceccadd88cf269)), refs [#110](https://github.com/CallMeQwerty/Qwerty-OS/issues/110)
* **gui:** save the settings on the disk ([#133](https://github.com/CallMeQwerty/Qwerty-OS/issues/133)) ([9d49b86](https://github.com/CallMeQwerty/Qwerty-OS/commit/9d49b86ae6c6180f662280e7874640f45cee715b51393ddba89e527eb2515121)), refs [#102](https://github.com/CallMeQwerty/Qwerty-OS/issues/102)
* **shell:** add commands for files and directories ([#120](https://github.com/CallMeQwerty/Qwerty-OS/issues/120)) ([02de975](https://github.com/CallMeQwerty/Qwerty-OS/commit/02de975baadfa51669ff6802bddee22250e5dd1d7cc88dc2ea37aa8e2920bdca)), refs [#17](https://github.com/CallMeQwerty/Qwerty-OS/issues/17)
* **shell:** do not halt or reboot while text is unsaved ([#137](https://github.com/CallMeQwerty/Qwerty-OS/issues/137)) ([2d1521a](https://github.com/CallMeQwerty/Qwerty-OS/commit/2d1521a5d34c4b20631fc4464ed6127d30625f2a73ef7e80d6e4374fbe2c7958)), refs [#130](https://github.com/CallMeQwerty/Qwerty-OS/issues/130) [#134](https://github.com/CallMeQwerty/Qwerty-OS/issues/134)


### Bug Fixes

* **fs:** keep every file sound after a power cut ([#132](https://github.com/CallMeQwerty/Qwerty-OS/issues/132)) ([86eed95](https://github.com/CallMeQwerty/Qwerty-OS/commit/86eed95a518c07b5387fc933edbab7601ce3357de64ad9ebf24f4322858e8089)), refs [#16](https://github.com/CallMeQwerty/Qwerty-OS/issues/16) [#130](https://github.com/CallMeQwerty/Qwerty-OS/issues/130)
* **gui:** ignore a second press after a click that was held ([#138](https://github.com/CallMeQwerty/Qwerty-OS/issues/138)) ([1373584](https://github.com/CallMeQwerty/Qwerty-OS/commit/13735847600171157c6d9d943ee920e9faeb9ec62b90f45b5a2b5c8f875ae879)), refs [#19](https://github.com/CallMeQwerty/Qwerty-OS/issues/19)
* **gui:** ignore a second press that reaches something else ([#135](https://github.com/CallMeQwerty/Qwerty-OS/issues/135)) ([e3610d9](https://github.com/CallMeQwerty/Qwerty-OS/commit/e3610d91e5fcd597274d05b20a005285c996e7b325ab68f4bbe8f2a4641ac460)), refs [#19](https://github.com/CallMeQwerty/Qwerty-OS/issues/19)
* **gui:** keep a held key where it was pressed ([#128](https://github.com/CallMeQwerty/Qwerty-OS/issues/128)) ([ac49b27](https://github.com/CallMeQwerty/Qwerty-OS/commit/ac49b27d2fb7feace15e8d0f68a1ecddabaa0f4453a2c15672fa2f8c2a2860d8)), refs [#19](https://github.com/CallMeQwerty/Qwerty-OS/issues/19)


### Documentation

* record the decisions after v0.3.0 ([#111](https://github.com/CallMeQwerty/Qwerty-OS/issues/111)) ([508d736](https://github.com/CallMeQwerty/Qwerty-OS/commit/508d736fdaf3c8fc35f35b2d2450ddc7f1bb25e70d238f5c45e739674c466a35))
* split the architecture guide by subsystem ([#113](https://github.com/CallMeQwerty/Qwerty-OS/issues/113)) ([f7c2b72](https://github.com/CallMeQwerty/Qwerty-OS/commit/f7c2b72d8a7e996a14d99e49dfe45faf1da69b74f50043a5a592ad3669bf6aec)), refs [#108](https://github.com/CallMeQwerty/Qwerty-OS/issues/108)


### Build System

* target i686 explicitly ([#112](https://github.com/CallMeQwerty/Qwerty-OS/issues/112)) ([51865d1](https://github.com/CallMeQwerty/Qwerty-OS/commit/51865d109acd74c06c0f467484ae9aeb5e7e08c456541c41e705bd151c020f05)), refs [#84](https://github.com/CallMeQwerty/Qwerty-OS/issues/84)

## [0.3.0](https://github.com/CallMeQwerty/Qwerty-OS/compare/v0.2.0...v0.3.0) (2026-12-21)


### Features

* **apps:** add the settings app ([#101](https://github.com/CallMeQwerty/Qwerty-OS/issues/101)) ([94f6a43](https://github.com/CallMeQwerty/Qwerty-OS/commit/94f6a435b41321b97fc5691a1b70c49c6753d8eebf1b8840f3d680726b463913)), refs [#11](https://github.com/CallMeQwerty/Qwerty-OS/issues/11)
* **gui:** add a start menu and app launcher ([#96](https://github.com/CallMeQwerty/Qwerty-OS/issues/96)) ([46ece52](https://github.com/CallMeQwerty/Qwerty-OS/commit/46ece523b2985ed8dd9f2292d366aeaea16d375517a04aa45364b21980224544)), refs [#10](https://github.com/CallMeQwerty/Qwerty-OS/issues/10)
* **gui:** add a widget toolkit and rebuild System and Welcome with it ([#93](https://github.com/CallMeQwerty/Qwerty-OS/issues/93)) ([8b582b0](https://github.com/CallMeQwerty/Qwerty-OS/commit/8b582b00719d234f2104e88f7985a68a0baa8bf7bf6d6dbf6f37ce07154d256f)), refs [#8](https://github.com/CallMeQwerty/Qwerty-OS/issues/8)
* **gui:** add desktop wallpapers ([#91](https://github.com/CallMeQwerty/Qwerty-OS/issues/91)) ([35be925](https://github.com/CallMeQwerty/Qwerty-OS/commit/35be92520642edbc3646015e9aafb2abcb621d10b9dcf36caa57a804436cbb61)), refs [#12](https://github.com/CallMeQwerty/Qwerty-OS/issues/12)
* **gui:** add text field, list, scrollbar and swatches to the toolkit ([#97](https://github.com/CallMeQwerty/Qwerty-OS/issues/97)) ([ca77ba6](https://github.com/CallMeQwerty/Qwerty-OS/commit/ca77ba6131faf7944ac415838af558bebb2ae90918008c252b267a49fff169f1)), refs [#8](https://github.com/CallMeQwerty/Qwerty-OS/issues/8)
* **gui:** minimize, maximize, resize and close windows ([#92](https://github.com/CallMeQwerty/Qwerty-OS/issues/92)) ([80c26bc](https://github.com/CallMeQwerty/Qwerty-OS/commit/80c26bc9288faf142ce672b5b2cfac9f881efaf8ec201034577273b73ba6d226)), refs [#9](https://github.com/CallMeQwerty/Qwerty-OS/issues/9)


### Bug Fixes

* **gui:** hover launched windows at once and clear taskbar on panic ([#100](https://github.com/CallMeQwerty/Qwerty-OS/issues/100)) ([8861d11](https://github.com/CallMeQwerty/Qwerty-OS/commit/8861d1117d8f114a38bf09ce931b87f922712cbf6b7a2027e16f806e4a255914)), refs [#96](https://github.com/CallMeQwerty/Qwerty-OS/issues/96) [#99](https://github.com/CallMeQwerty/Qwerty-OS/issues/99)
* **gui:** keep 60 px of title bar beside the buttons at the left edge ([#95](https://github.com/CallMeQwerty/Qwerty-OS/issues/95)) ([5fad297](https://github.com/CallMeQwerty/Qwerty-OS/commit/5fad297fac126afd5ab044d5b6997aea1241c0990935ace7ab1142001245877b)), refs [#94](https://github.com/CallMeQwerty/Qwerty-OS/issues/94)
* **kernel:** let the paging self-test pass with 4 MiB of RAM ([#86](https://github.com/CallMeQwerty/Qwerty-OS/issues/86)) ([70620a7](https://github.com/CallMeQwerty/Qwerty-OS/commit/70620a724b9b41dd1b9e692aa98f162e5ce258e5ae4905c96f34d8b6cc359e15)), refs [#79](https://github.com/CallMeQwerty/Qwerty-OS/issues/79)
* **kernel:** trim the heap before heaptest compares its size ([#87](https://github.com/CallMeQwerty/Qwerty-OS/issues/87)) ([2630e16](https://github.com/CallMeQwerty/Qwerty-OS/commit/2630e16c3a241e6b26f63dd33e9ea34be44fa49aa21dfd48e79e26f8d51a682e)), refs [#81](https://github.com/CallMeQwerty/Qwerty-OS/issues/81)


### Documentation

* record the decisions after v0.2.0 ([#83](https://github.com/CallMeQwerty/Qwerty-OS/issues/83)) ([56ac353](https://github.com/CallMeQwerty/Qwerty-OS/commit/56ac3535fd340699f655084a34b7e3efbc41d4f5ccfd011230ab6d4a548226c6))
* refresh the README screenshot for 0.3.0 ([#104](https://github.com/CallMeQwerty/Qwerty-OS/issues/104)) ([7d94428](https://github.com/CallMeQwerty/Qwerty-OS/commit/7d944288862863f571e8bd61fd413f945e6c4eb52d0e0e8a7ab02617db580319))
* warn about GitHub closing keywords in CLAUDE.md ([#89](https://github.com/CallMeQwerty/Qwerty-OS/issues/89)) ([04275d5](https://github.com/CallMeQwerty/Qwerty-OS/commit/04275d5d17ef4dbba91bbfdf8858df8b3542c62fa0b959cc33014dc19ad884a9))
* warn about passing scripts through wsl in CLAUDE.md ([#98](https://github.com/CallMeQwerty/Qwerty-OS/issues/98)) ([ea2b599](https://github.com/CallMeQwerty/Qwerty-OS/commit/ea2b599598ea09339435ec37c49ad325dea49c80f9ca4ed543f6cb281c9a6e0f))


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
