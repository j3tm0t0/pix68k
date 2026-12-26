// tools/gen_fpu_tables.py が作った表 (#627)。手で直さないこと。導き方はスクリプトの先頭の注釈。
// WK の値は (hi * 2^64 + lo) / 2^127 * 2^exp。

static const WK K_PI = {0xc90fdaa22168c234ull, 0xc4c6628b80dc1cd1ull, 1}; // π
static const WK K_PI_2 = {0xc90fdaa22168c234ull, 0xc4c6628b80dc1cd1ull, 0}; // π/2
static const WK K_LN2 = {0xb17217f7d1cf79abull, 0xc9e3b39803f2f6afull, -1}; // ln 2
static const WK K_LN10 = {0x935d8dddaaa8ac16ull, 0xea56d62b82d30a29ull, 1}; // ln 10
static const WK K_LOG2E = {0xb8aa3b295c17f0bbull, 0xbe87fed0691d3e89ull, 0}; // log2(e) = 1 / ln 2
static const WK K_LOG10E = {0xde5bd8a937287195ull, 0x355baaafad33dc32ull, -2}; // log10(e) = 1 / ln 10
static const WK K_LOG2_10 = {0xd49a784bcd1b8afeull, 0x492bf6ff4dafdb4dull, 1}; // log2(10) = ln 10 / ln 2
static const WK K_LOG10_2 = {0x9a209a84fbcff798ull, 0x8f8959ac0b7c9178ull, -2}; // log10(2) = ln 2 / ln 10
static const WK K_SQRT2 = {0xb504f333f9de6484ull, 0x597d89b3754abe9full, 0}; // √2
static const WK K_LN2_HI = {0xb17217f7d1cf79abull, 0xc9e3b39800000000ull, -1}; // ln 2 の上位 96 ビット
static const WK K_LN2_LO = {0xfcbdabd03cd0c99cull, 0xa62d8b628345d6e3ull, -103}; // ln 2 - HI
static const WK K_LOG10_2_HI = {0x9a209a84fbcff798ull, 0x8f8959ac00000000ull, -2}; // log10(2) の上位 96 ビット
static const WK K_LOG10_2_LO = {0xb7c917826ad30c54ull, 0x3d1f3498a5e6f26bull, -102}; // log10(2) - HI

static const WK K_INV_FACT[41] = {
    {0x8000000000000000ull, 0x0000000000000000ull, 0}, // 1/0!
    {0x8000000000000000ull, 0x0000000000000000ull, 0}, // 1/1!
    {0x8000000000000000ull, 0x0000000000000000ull, -1}, // 1/2!
    {0xaaaaaaaaaaaaaaaaull, 0xaaaaaaaaaaaaaaabull, -3}, // 1/3!
    {0xaaaaaaaaaaaaaaaaull, 0xaaaaaaaaaaaaaaabull, -5}, // 1/4!
    {0x8888888888888888ull, 0x8888888888888889ull, -7}, // 1/5!
    {0xb60b60b60b60b60bull, 0x60b60b60b60b60b6ull, -10}, // 1/6!
    {0xd00d00d00d00d00dull, 0x00d00d00d00d00d0ull, -13}, // 1/7!
    {0xd00d00d00d00d00dull, 0x00d00d00d00d00d0ull, -16}, // 1/8!
    {0xb8ef1d2ab6399c7dull, 0x560e4472800b8ef2ull, -19}, // 1/9!
    {0x93f27dbbc4fae397ull, 0x780b69f5333c725bull, -22}, // 1/10!
    {0xd7322b3faa271c7full, 0x3a3f25c1bee38f10ull, -26}, // 1/11!
    {0x8f76c77fc6c4bdaaull, 0x26d4c3d67f425f60ull, -29}, // 1/12!
    {0xb092309d43684be5ull, 0x1c198e91d7b4269eull, -33}, // 1/13!
    {0xc9cba54603e4e905ull, 0xd6f8a2efd1f27546ull, -37}, // 1/14!
    {0xd73f9f399dc0f88eull, 0xc32b58774657f48full, -41}, // 1/15!
    {0xd73f9f399dc0f88eull, 0xc32b58774657f48full, -45}, // 1/16!
    {0xca963b81856a5359ull, 0x3028cbbb8d7ff53cull, -49}, // 1/17!
    {0xb413c31dcbecbbddull, 0x8024435161554bc3ull, -53}, // 1/18!
    {0x97a4da340a0ab926ull, 0x50f61dbdcb3a5abfull, -57}, // 1/19!
    {0xf2a15d201011283dull, 0x4e5695fc785d5dffull, -62}, // 1/20!
    {0xb8dc77b6e7ab8c5full, 0x78a37e77372290c2ull, -66}, // 1/21!
    {0x8671cb6dbfc294a2ull, 0x86485bf99c763abcull, -70}, // 1/22!
    {0xbb0da098b1c0cecbull, 0xdc3826ebfb13cc27ull, -75}, // 1/23!
    {0xf96780cb97abbe65ull, 0x25a033e54ec51034ull, -80}, // 1/24!
    {0x9f9e66e8b2fd46a7ull, 0x22520cbbb7885c4aull, -84}, // 1/25!
    {0xc4742fe35272cd1cull, 0x790285d3580a4a34ull, -89}, // 1/26!
    {0xe8d58e16e6751905ull, 0x4d0c78aea13b9a50ull, -94}, // 1/27!
    {0x850c5131a842e9b9ull, 0xe2e28e1aa546a152ull, -98}, // 1/28!
    {0x92cfcc5a1ac56bd5ull, 0xf1873bb378948eb3ull, -103}, // 1/29!
    {0x9c9962823eb07306ull, 0x56f6a614c4e2ba59ull, -108}, // 1/30!
    {0xa1a6973c1fade217ull, 0x0f7237d35fe1c89eull, -113}, // 1/31!
    {0xa1a6973c1fade217ull, 0x0f7237d35fe1c89eull, -118}, // 1/32!
    {0x9cc092a6e86a8da9ull, 0xc166ffd4ba113ea8ull, -123}, // 1/33!
    {0x9388118e07ebd09full, 0xc515a57ceb5b8644ull, -128}, // 1/34!
    {0x86e2ce38b6c8f941ull, 0x9e3fad3f0311d9d8ull, -133}, // 1/35!
    {0xefcc194861654958ull, 0x35c6895393adf50eull, -139}, // 1/36!
    {0xcf6468e4a742d7a6ull, 0x3c58ae1ec4e979feull, -144}, // 1/37!
    {0xaea565ce061d5748ull, 0x9e9b85276273c50cull, -149}, // 1/38!
    {0x8f4ca24d25d66f00ull, 0x8223b575a61d597aull, -154}, // 1/39!
    {0xe5476a1509571800ull, 0xd0392255d6955bf6ull, -160}, // 1/40!
};
static const WK K_INV_ODD[41] = {
    {0x8000000000000000ull, 0x0000000000000000ull, 0}, // 1/1
    {0xaaaaaaaaaaaaaaaaull, 0xaaaaaaaaaaaaaaabull, -2}, // 1/3
    {0xccccccccccccccccull, 0xcccccccccccccccdull, -3}, // 1/5
    {0x9249249249249249ull, 0x2492492492492492ull, -3}, // 1/7
    {0xe38e38e38e38e38eull, 0x38e38e38e38e38e4ull, -4}, // 1/9
    {0xba2e8ba2e8ba2e8bull, 0xa2e8ba2e8ba2e8baull, -4}, // 1/11
    {0x9d89d89d89d89d89ull, 0xd89d89d89d89d89eull, -4}, // 1/13
    {0x8888888888888888ull, 0x8888888888888889ull, -4}, // 1/15
    {0xf0f0f0f0f0f0f0f0ull, 0xf0f0f0f0f0f0f0f1ull, -5}, // 1/17
    {0xd79435e50d79435eull, 0x50d79435e50d7943ull, -5}, // 1/19
    {0xc30c30c30c30c30cull, 0x30c30c30c30c30c3ull, -5}, // 1/21
    {0xb21642c8590b2164ull, 0x2c8590b21642c859ull, -5}, // 1/23
    {0xa3d70a3d70a3d70aull, 0x3d70a3d70a3d70a4ull, -5}, // 1/25
    {0x97b425ed097b425eull, 0xd097b425ed097b42ull, -5}, // 1/27
    {0x8d3dcb08d3dcb08dull, 0x3dcb08d3dcb08d3eull, -5}, // 1/29
    {0x8421084210842108ull, 0x4210842108421084ull, -5}, // 1/31
    {0xf83e0f83e0f83e0full, 0x83e0f83e0f83e0f8ull, -6}, // 1/33
    {0xea0ea0ea0ea0ea0eull, 0xa0ea0ea0ea0ea0eaull, -6}, // 1/35
    {0xdd67c8a60dd67c8aull, 0x60dd67c8a60dd67dull, -6}, // 1/37
    {0xd20d20d20d20d20dull, 0x20d20d20d20d20d2ull, -6}, // 1/39
    {0xc7ce0c7ce0c7ce0cull, 0x7ce0c7ce0c7ce0c8ull, -6}, // 1/41
    {0xbe82fa0be82fa0beull, 0x82fa0be82fa0be83ull, -6}, // 1/43
    {0xb60b60b60b60b60bull, 0x60b60b60b60b60b6ull, -6}, // 1/45
    {0xae4c415c9882b931ull, 0x0572620ae4c415caull, -6}, // 1/47
    {0xa72f05397829cbc1ull, 0x4e5e0a72f0539783ull, -6}, // 1/49
    {0xa0a0a0a0a0a0a0a0ull, 0xa0a0a0a0a0a0a0a1ull, -6}, // 1/51
    {0x9a90e7d95bc609a9ull, 0x0e7d95bc609a90e8ull, -6}, // 1/53
    {0x94f2094f2094f209ull, 0x4f2094f2094f2095ull, -6}, // 1/55
    {0x8fb823ee08fb823eull, 0xe08fb823ee08fb82ull, -6}, // 1/57
    {0x8ad8f2fba9386822ull, 0xb63cbeea4e1a08aeull, -6}, // 1/59
    {0x864b8a7de6d1d608ull, 0x64b8a7de6d1d6086ull, -6}, // 1/61
    {0x8208208208208208ull, 0x2082082082082082ull, -6}, // 1/63
    {0xfc0fc0fc0fc0fc0full, 0xc0fc0fc0fc0fc0fcull, -7}, // 1/65
    {0xf4898d5f85bb3950ull, 0x3d226357e16ece54ull, -7}, // 1/67
    {0xed7303b5cc0ed730ull, 0x3b5cc0ed7303b5ccull, -7}, // 1/69
    {0xe6c2b4481cd85689ull, 0x039b0ad12073615aull, -7}, // 1/71
    {0xe070381c0e070381ull, 0xc0e070381c0e0704ull, -7}, // 1/73
    {0xda740da740da740dull, 0xa740da740da740daull, -7}, // 1/75
    {0xd4c77b03531dec0dull, 0x4c77b03531dec0d5ull, -7}, // 1/77
    {0xcf6474a8819ec8e9ull, 0x51033d91d2a2067bull, -7}, // 1/79
    {0xca4587e6b74f0329ull, 0x161f9add3c0ca458ull, -7}, // 1/81
};
static const WK K_EXP2_64[64] = {
    {0x8000000000000000ull, 0x0000000000000000ull, 0}, // 2^(0/64)
    {0x8164d1f3bc030773ull, 0x7be56527bd14def5ull, 0}, // 2^(1/64)
    {0x82cd8698ac2ba1d7ull, 0x3e2a475b46520bffull, 0}, // 2^(2/64)
    {0x843a28c3acde4046ull, 0x1af92eca13fd1582ull, 0}, // 2^(3/64)
    {0x85aac367cc487b14ull, 0xc5c95b8c2154c1b2ull, 0}, // 2^(4/64)
    {0x871f61969e8d1010ull, 0x3a1727c57b52a956ull, 0}, // 2^(5/64)
    {0x88980e8092da8527ull, 0x5df8d76c98c67563ull, 0}, // 2^(6/64)
    {0x8a14d575496efd9aull, 0x080ca1d92c3680c2ull, 0}, // 2^(7/64)
    {0x8b95c1e3ea8bd6e6ull, 0xfbe4628758a53c90ull, 0}, // 2^(8/64)
    {0x8d1adf5b7e5ba9e5ull, 0xb4c7b4968e41ad36ull, 0}, // 2^(9/64)
    {0x8ea4398b45cd53c0ull, 0x2dc0144c8783d4c6ull, 0}, // 2^(10/64)
    {0x9031dc431466b1dcull, 0x775814a8494e87e2ull, 0}, // 2^(11/64)
    {0x91c3d373ab11c336ull, 0x0fd6d8e0ae5ac9d8ull, 0}, // 2^(12/64)
    {0x935a2b2f13e6e92bull, 0xd339940e9d924ee7ull, 0}, // 2^(13/64)
    {0x94f4efa8fef70961ull, 0x2e8afad12551de54ull, 0}, // 2^(14/64)
    {0x96942d3720185a00ull, 0x48ea9b683a9c22c5ull, 0}, // 2^(15/64)
    {0x9837f0518db8a96full, 0x46ad23182e42f6f6ull, 0}, // 2^(16/64)
    {0x99e0459320b7fa64ull, 0xe43086cb34b5fcafull, 0}, // 2^(17/64)
    {0x9b8d39b9d54e5538ull, 0xa2a817a2a3cc3f1full, 0}, // 2^(18/64)
    {0x9d3ed9a72cffb750ull, 0xde494cf050e99b0bull, 0}, // 2^(19/64)
    {0x9ef5326091a111adull, 0xa0911f09ebb9fdd1ull, 0}, // 2^(20/64)
    {0xa0b0510fb9714fc2ull, 0x192dc79edb0fd9a9ull, 0}, // 2^(21/64)
    {0xa27043030c496818ull, 0x9b7a04ef80cfdea8ull, 0}, // 2^(22/64)
    {0xa43515ae09e6809eull, 0x0d1db4831781e1efull, 0}, // 2^(23/64)
    {0xa5fed6a9b15138eaull, 0x1cbd7f621710701bull, 0}, // 2^(24/64)
    {0xa7cd93b4e9653569ull, 0x9ec5b4d5039f72afull, 0}, // 2^(25/64)
    {0xa9a15ab4ea7c0ef8ull, 0x541e24ec3531fa73ull, 0}, // 2^(26/64)
    {0xab7a39b5a93ed337ull, 0x658023b2759e0079ull, 0}, // 2^(27/64)
    {0xad583eea42a14ac6ull, 0x4980a8c8f59a2ec4ull, 0}, // 2^(28/64)
    {0xaf3b78ad690a4374ull, 0xdf26101ccbb35033ull, 0}, // 2^(29/64)
    {0xb123f581d2ac258full, 0x87d037e96d215d8eull, 0}, // 2^(30/64)
    {0xb311c412a9112489ull, 0x3ecf14dc798a519cull, 0}, // 2^(31/64)
    {0xb504f333f9de6484ull, 0x597d89b3754abe9full, 0}, // 2^(32/64)
    {0xb6fd91e328d17791ull, 0x07165f0ddd541a5aull, 0}, // 2^(33/64)
    {0xb8fbaf4762fb9ee9ull, 0x1b879778566b65a2ull, 0}, // 2^(34/64)
    {0xbaff5ab2133e45fbull, 0x74d519d24593838cull, 0}, // 2^(35/64)
    {0xbd08a39f580c36beull, 0xa8811fb66d0faf7aull, 0}, // 2^(36/64)
    {0xbf1799b67a731082ull, 0xe815d0abcbf0b851ull, 0}, // 2^(37/64)
    {0xc12c4cca66709456ull, 0x7c457d59a50087b5ull, 0}, // 2^(38/64)
    {0xc346ccda24976407ull, 0x20ec856128b83a42ull, 0}, // 2^(39/64)
    {0xc5672a115506daddull, 0x3e2ad0c964dd9f37ull, 0}, // 2^(40/64)
    {0xc78d74c8abb9b15cull, 0xc13a2e3976c0277eull, 0}, // 2^(41/64)
    {0xc9b9bd866e2f27a2ull, 0x80e1f92a0511697eull, 0}, // 2^(42/64)
    {0xcbec14fef2727c5cull, 0xf4907c8f45ebf6ddull, 0}, // 2^(43/64)
    {0xce248c151f8480e3ull, 0xe235838f95f2c6edull, 0}, // 2^(44/64)
    {0xd06333daef2b2594ull, 0xd6d45c6559a4d502ull, 0}, // 2^(45/64)
    {0xd2a81d91f12ae45aull, 0x12248e57c3de4028ull, 0}, // 2^(46/64)
    {0xd4f35aabcfedfa1full, 0x5921deffa6262c5bull, 0}, // 2^(47/64)
    {0xd744fccad69d6af4ull, 0x39a68bb9902d3fdeull, 0}, // 2^(48/64)
    {0xd99d15c278afd7b5ull, 0xfe873deca3e12bacull, 0}, // 2^(49/64)
    {0xdbfbb797daf23755ull, 0x3d840d5a9e29aa64ull, 0}, // 2^(50/64)
    {0xde60f4825e0e9123ull, 0xdd07a2d9e8466859ull, 0}, // 2^(51/64)
    {0xe0ccdeec2a94e111ull, 0x065895048dd333caull, 0}, // 2^(52/64)
    {0xe33f8972be8a5a51ull, 0x09bfe90795980eedull, 0}, // 2^(53/64)
    {0xe5b906e77c8348a8ull, 0x1e5e8f4a4edbb0edull, 0}, // 2^(54/64)
    {0xe8396a503c4bdc68ull, 0x791790d0ac70c7deull, 0}, // 2^(55/64)
    {0xeac0c6e7dd24392eull, 0xd02d75b3706e54fbull, 0}, // 2^(56/64)
    {0xed4f301ed9942b84ull, 0x600d2db6a64bfb12ull, 0}, // 2^(57/64)
    {0xefe4b99bdcdaf5cbull, 0x46561cf6948db913ull, 0}, // 2^(58/64)
    {0xf281773c59ffb139ull, 0xe8980a9cc8f47a4bull, 0}, // 2^(59/64)
    {0xf5257d152486cc2cull, 0x7b9d0c7aed980fc3ull, 0}, // 2^(60/64)
    {0xf7d0df730ad13bb8ull, 0xfe90d496d60fb6ebull, 0}, // 2^(61/64)
    {0xfa83b2db722a033aull, 0x7c25bb14315d7fcdull, 0}, // 2^(62/64)
    {0xfd3e0c0cf486c174ull, 0x853f3a5931e0ee03ull, 0}, // 2^(63/64)
};
static const WK K_ATAN16[17] = {
    {0, 0, 0}, // atan(0) (使わない)
    {0xffaaddb967ef4e36ull, 0xcb2792dc0e2e0d51ull, -5}, // atan(1/16)
    {0xfeadd4d5617b6e32ull, 0xc897989f3e888ef8ull, -4}, // atan(2/16)
    {0xbdcbda5e72d81134ull, 0x7b0b4f881c9c7488ull, -3}, // atan(3/16)
    {0xfadbafc96406eb15ull, 0x6dc79ef5f7a217e6ull, -3}, // atan(4/16)
    {0x9b13b9b83f5e5e69ull, 0xc5abb498d27af328ull, -2}, // atan(5/16)
    {0xb7b0ca0f26f78473ull, 0x8aa32122dcfe4483ull, -2}, // atan(6/16)
    {0xd327761e611fe5b6ull, 0x427c95e9001e7136ull, -2}, // atan(7/16)
    {0xed63382b0dda7b45ull, 0x6fe445ecbc3a8d03ull, -2}, // atan(8/16)
    {0x832bf4a6d9867e2aull, 0x4b6a09cb61a515c1ull, -1}, // atan(9/16)
    {0x8f005d5ef7f59f9bull, 0x5c835e1665c43748ull, -1}, // atan(10/16)
    {0x9a2f80e671bdda20ull, 0x4226f8e2204ff3bdull, -1}, // atan(11/16)
    {0xa4bc7d1934f70924ull, 0x19a87f2a457dac9full, -1}, // atan(12/16)
    {0xaeac4c38b4d8c080ull, 0x14725e2f3e52070aull, -1}, // atan(13/16)
    {0xb8053e2bc2319e73ull, 0xcb2da55210a4443dull, -1}, // atan(14/16)
    {0xc0ce85b8ac526640ull, 0x89dd62c46e92fa25ull, -1}, // atan(15/16)
    {0xc90fdaa22168c234ull, 0xc4c6628b80dc1cd1ull, -1}, // atan(16/16)
};

static const int TWO_OVER_PI_WORDS = 272;
static const uint64_t TWO_OVER_PI[272] = {
    0xa2f9836e4e441529ull, 0xfc2757d1f534ddc0ull, 0xdb6295993c439041ull, 0xfe5163abdebbc561ull,
    0xb7246e3a424dd2e0ull, 0x06492eea09d1921cull, 0xfe1deb1cb129a73eull, 0xe88235f52ebb4484ull,
    0xe99c7026b45f7e41ull, 0x3991d639835339f4ull, 0x9c845f8bbdf9283bull, 0x1ff897ffde05980full,
    0xef2f118b5a0a6d1full, 0x6d367ecf27cb09b7ull, 0x4f463f669e5fea2dull, 0x7527bac7ebe5f17bull,
    0x3d0739f78a5292eaull, 0x6bfb5fb11f8d5d08ull, 0x56033046fc7b6babull, 0xf0cfbc209af4361dull,
    0xa9e391615ee61b08ull, 0x6599855f14a06840ull, 0x8dffd8804d732731ull, 0x06061556ca73a8c9ull,
    0x60e27bc08c6b47c4ull, 0x19c367cddce8092aull, 0x8359c4768b961ca6ull, 0xddaf44d15719053eull,
    0xa5ff07053f7e33e8ull, 0x32c2de4f98327dbbull, 0xc33d26ef6b1e5ef8ull, 0x9f3a1f35caf27f1dull,
    0x87f121907c7c246aull, 0xfa6ed5772d30433bull, 0x15c614b59d19c3c2ull, 0xc4ad414d2c5d000cull,
    0x467d862d71e39ac6ull, 0x9b0062337cd2b497ull, 0xa7b4d55537f63ed7ull, 0x1810a3fc764d2a9dull,
    0x64abd770f87c6357ull, 0xb07ae715175649c0ull, 0xd9d63b3884a7cb23ull, 0x24778ad623545ab9ull,
    0x1f001b0af1dfce19ull, 0xff319f6a1e666157ull, 0x9947fbacd87f7eb7ull, 0x652289e83260bfe6ull,
    0xcdc4ef09366cd43full, 0x5dd7de16de3b5892ull, 0x9bde2822d2e88628ull, 0x4d58e232cac616e3ull,
    0x08cb7de050c017a7ull, 0x1df35be01834132eull, 0x6212830148835b8eull, 0xf57fb0adf2e91e43ull,
    0x4a48d36710d8ddaaull, 0x425faece616aa428ull, 0x0ab499d3f2a6067full, 0x775c83c2a3883c61ull,
    0x78738a5a8cafbdd7ull, 0x6f63a62dcbbff4efull, 0x818d67c12645ca55ull, 0x36d9cad2a8288d61ull,
    0xc277c9121426049bull, 0x4612c459c444c5c8ull, 0x91b24df31700ad43ull, 0xd4e5492910d5fdfcull,
    0xbe00cc941eeece70ull, 0xf53e1380f1ecc3e7ull, 0xb328f8c79405933eull, 0x71c1b3092ef3450bull,
    0x9c12887b20ab9fb5ull, 0x2ec292472f327b6dull, 0x550c90a7721fe76bull, 0x96cb314a1679e279ull,
    0x4189dff49794e884ull, 0xe6e29731996bed88ull, 0x365f5f0efdbbb49aull, 0x486ca46742727132ull,
    0x5d8db8159f09e5bcull, 0x25318d3974f71c05ull, 0x30010c0d68084b58ull, 0xee2c90aa4702e774ull,
    0x24d6bda67df77248ull, 0x6eef169fa6948ef6ull, 0x91b45153d1f20acfull, 0x3398207e4bf56863ull,
    0xb25f3edd035d407full, 0x8985295255c06437ull, 0x10d86d324832754cull, 0x5bd4714e6e5445c1ull,
    0x090b69f52ad56614ull, 0x9d072750045ddb3bull, 0xb4c576ea17f9877dull, 0x6b49ba271d296996ull,
    0xacccc65414ad6ae2ull, 0x9089d98850722cbeull, 0xa4049407777030f3ull, 0x27fc00a871ea49c2ull,
    0x663de06483dd9797ull, 0x3fa3fd94438c860dull, 0xde41319d39928c70ull, 0xdde7b7173bdf082bull,
    0x3715a0805c93805aull, 0x921110d8e80faf80ull, 0x6c4bffdb0f903876ull, 0x185915a562bbcb61ull,
    0xb989c7bd401004f2ull, 0xd2277549f6b6ebbbull, 0x22dbaa140a2f2689ull, 0x768364333b091a94ull,
    0x0eaa3a51c2a31daeull, 0xedaf12265c4dc26dull, 0x9c7a2d9756c0833full, 0x03f6f0098c402b99ull,
    0x316d07b43915200cull, 0x5bc3d8c492f54badull, 0xc6a5ca4ecd37a736ull, 0xa9e69492ab6842ddull,
    0xde6319ef8c76528bull, 0x6837dbfcaba1ae31ull, 0x15dfa1ae00dafb0cull, 0x664d64b705ed3065ull,
    0x29bf56573aff47b9ull, 0xf96af3be75df9328ull, 0x3080abf68c6615cbull, 0x040622fa1de4d9a4ull,
    0xb33d8f1b5709cd36ull, 0xe9424ea4be13b523ull, 0x331aaaf0a8654fa5ull, 0xc1d20f3f0bcd785bull,
    0x76f923048b7b7217ull, 0x8953a6c6e26e6f00ull, 0xebef584a9bb7dac4ull, 0xba66aacfcf761d02ull,
    0xd12df1b1c1998c77ull, 0xadc3da4886a05df7ull, 0xf480c62ff0ac9aecull, 0xddbc5c3f6dded01full,
    0xc790b6db2a3a25a3ull, 0x9aaf009353ad0457ull, 0xb6b42d297e804ba7ull, 0x07da0eaa76a1597bull,
    0x2a12162db7dcfde5ull, 0xfafedb89fdbe896cull, 0x76e4fca90670803eull, 0x156e85ff87fd073eull,
    0x2833676186182aeaull, 0xbd4dafe7b36e6d8full, 0x3967955bbf3148d7ull, 0x8416df30432dc735ull,
    0x6125ce70c9b8cb30ull, 0xfd6cbfa200a4e46cull, 0x05a0dd5a476f21d2ull, 0x1262845cb9496170ull,
    0xe0566b0152993755ull, 0x50b7d51ec4f1335full, 0x6e13e4305da92e85ull, 0xc3b21d3632a1a4b7ull,
    0x08d4b1ea21f716e4ull, 0x698f77ff2780030cull, 0x2d408da0cd4f99a5ull, 0x20d3a2b30a5d2f42ull,
    0xf9b4cbda11d0be7dull, 0xc1db9bbd17ab81a2ull, 0xca5c6a0817552e55ull, 0x0027f0147f8607e1ull,
    0x640b148d4196debeull, 0x872afddab6256b34ull, 0x897bfef3059ebfb9ull, 0x4f6a68a82a4a5ac4ull,
    0x4fbcf82d985ad795ull, 0xc7f48d4d0da63a20ull, 0x5f57a4b13f149538ull, 0x800120cc86dd71b6ull,
    0xdec9f560bf11654dull, 0x6b0701acb08cd0c0ull, 0xb24855510efb1ec3ull, 0x72953b06a33540c0ull,
    0x7bdc06cc45e0fa29ull, 0x4ec8cad641f3e8deull, 0x647cd8649b31bed9ull, 0xc397a4d45877c5e3ull,
    0x6913daf03c3aba46ull, 0x18465f7555f5bdd2ull, 0xc6926e5d2eaced44ull, 0x0e423e1c87c461e9ull,
    0xfd29f3d6e7ca7c22ull, 0x35916fc5e0088dd7ull, 0xffe26a6ec6fdb0c1ull, 0x0893745d7cb2ad6bull,
    0x9d6ecd7b723e6a11ull, 0xc6a9cff7df7329baull, 0xc9b55100b70db2e2ull, 0x24ba74607de58ad8ull,
    0x742c150d0c188194ull, 0x667e162901767a9full, 0xbefdfdef4556367eull, 0xd913d9ecb9ba8bfcull,
    0x97c427a831c36ef1ull, 0x36c59456a8d8b5a8ull, 0xb40ecccf2d891234ull, 0x576f89562ce3ce99ull,
    0xb920d6aa5e6b9c2aull, 0x3ecc5f114a0bfdfbull, 0xf4e16d3b8e2c86e2ull, 0x84d4e9a9b4fcd1eeull,
    0xefc9352e61392f44ull, 0x2138c8d91b0afc81ull, 0x6a4afbd81c2f84b4ull, 0x538c994ecc2254dcull,
    0x552ad6c6c096190bull, 0xb8701a649569605aull, 0x26ee523f0f117f11ull, 0xb5f4f5cbfc2dbc34ull,
    0xeebc34cc5de8605eull, 0xdd9b8e67ef3392b8ull, 0x17c99b5861bc57e1ull, 0xc68351103ed84871ull,
    0xdddd1c2da118af46ull, 0x2c21d7f359987ad9ull, 0xc0549efa864ffc06ull, 0x56ae79e536228922ull,
    0xad38dc9367aae855ull, 0x3826829be7caa40dull, 0x51b133990ed7a948ull, 0x0569f0b265a7887full,
    0x974c8836d1f9b392ull, 0x214a827b21cf98dcull, 0x9f405547dc3a74e1ull, 0x42eb67df9dfe5fd4ull,
    0x5ea4677b7aacbaa2ull, 0xf65523882b55ba41ull, 0x086e59862a218347ull, 0x39e6e389d49ee540ull,
    0xfb49e956ffca0f1cull, 0x8a59c52bfa94c5c1ull, 0xd3cfc50fae5adb86ull, 0xc5476243853b8621ull,
    0x94792c8761107b4cull, 0x2a1a2c8012bf4390ull, 0x2688893c78e4c4a8ull, 0x7bdbe5c23ac4eaf4ull,
    0x268a67f7bf920d2bull, 0xa365b1933d0b7cbdull, 0xdc51a463dd27dde1ull, 0x6919949a9529a828ull,
    0xce68b4ed09209f44ull, 0xca984e638270237cull, 0x7e32b90f8ef5a7e7ull, 0x561408f1212a9db5ull,
    0x4d7e6f5119a5abf9ull, 0xb5d6df8261dd9602ull, 0x36169f3ac4a1a283ull, 0x6ded727a8d39a9b8ull,
    0x825c326b5b2746edull, 0x34007700d255f4fcull, 0x4d59018071e0e13full, 0x89b295f364a8f1aeull,
    0xa74b38fc4ceab2bbull, 0x47270babc3a734baull, 0x6052dd34f8563aebull, 0x7e8a31bb365895b7ull,
    0x47f7a994c3aad392ull, 0x251e7f3ed8974ebbull, 0xa94fd8ae01e661b4ull, 0x393d8ea523aa3306ull,
    0x8e1633b53bb1881dull, 0x3a9d4013d0cc1be5ull, 0xf862e73bf28f39b5ull, 0xbf0bc23522747ea2ull,
};

struct RomEntry { uint8_t off; int16_t exp; uint64_t hi, lo; };
static const RomEntry ROM_CONSTANTS[] = {
    {0x00, 1, 0xc90fdaa22168c234ull, 0xc4c6628b80dc1cd1ull}, // π
    {0x0b, -2, 0x9a209a84fbcff798ull, 0x8f8959ac0b7c9179ull}, // log10(2)
    {0x0c, 1, 0xadf85458a2bb4a9aull, 0xafdc5620273d3cf1ull}, // e
    {0x0d, 0, 0xb8aa3b295c17f0bbull, 0xbe87fed0691d3e89ull}, // log2(e)
    {0x0e, -2, 0xde5bd8a937287195ull, 0x355baaafad33dc33ull}, // log10(e)
    {0x30, -1, 0xb17217f7d1cf79abull, 0xc9e3b39803f2f6afull}, // ln 2
    {0x31, 1, 0x935d8dddaaa8ac16ull, 0xea56d62b82d30a29ull}, // ln 10
    {0x32, 0, 0x8000000000000000ull, 0x0000000000000000ull}, // 10^0
    {0x33, 3, 0xa000000000000000ull, 0x0000000000000000ull}, // 10^1
    {0x34, 6, 0xc800000000000000ull, 0x0000000000000000ull}, // 10^2
    {0x35, 13, 0x9c40000000000000ull, 0x0000000000000000ull}, // 10^4
    {0x36, 26, 0xbebc200000000000ull, 0x0000000000000000ull}, // 10^8
    {0x37, 53, 0x8e1bc9bf04000000ull, 0x0000000000000000ull}, // 10^16
    {0x38, 106, 0x9dc5ada82b70b59dull, 0xf020000000000000ull}, // 10^32
    {0x39, 212, 0xc2781f49ffcfa6d5ull, 0x3cbf6b71c76b25fbull}, // 10^64
    {0x3a, 425, 0x93ba47c980e98cdfull, 0xc66f336c36b10137ull}, // 10^128
    {0x3b, 850, 0xaa7eebfb9df9de8dull, 0xddbb901b98feeab7ull}, // 10^256
    {0x3c, 1700, 0xe319a0aea60e91c6ull, 0xcc655c54bc5058f9ull}, // 10^512
    {0x3d, 3401, 0xc976758681750c17ull, 0x650d3d28f18b50cfull}, // 10^1024
    {0x3e, 6803, 0x9e8b3b5dc53d5de4ull, 0xa74d28ce329ace53ull}, // 10^2048
    {0x3f, 13606, 0xc46052028a20979aull, 0xc94c153f804a4a93ull}, // 10^4096
};
