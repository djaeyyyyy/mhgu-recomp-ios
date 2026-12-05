# Memori di iOS (iPhone 4–6 GB)

Kode: `runtime/platform/darwin_memory.inc`. Renderer tidak diubah; file ini hanya mengatur environment variable yang memang
sudah dibaca runtime, mendengarkan memory warning, dan mencatat pemakaian memori.

## Profil otomatis (RAM di bawah 7 GB)

| Variable | Nilai | Efek | Trade-off |
|---|---|---|---|
| `MHGU_VK_RESERVE_MB` | `0` | Tidak ada cadangan memori GPU saat startup (bawaan desktop: s.d. 1 GB, maks. ¼ budget) | Blok VMA dialokasikan saat bermain; mungkin ada hitch kecil sekali saja |
| `MHGU_VK_STAGING` | `0` | Tidak ada 4 × 32 MB staging buffer di awal | Chunk dibuat saat dibutuhkan |
| `MHGU_VK_SPARE_CHUNK` | `0` | Tidak ada chunk cadangan 32 MB | Sama seperti di atas |
| `MHGU_VK_VC_MB` | `192` / `256` | Batas vertex cache; hanya berpengaruh pada build `IOS_WRITE_WATCH=1` | Tidak ada pada build biasa |
| `MVK_CONFIG_SHADER_COMPRESSION_ALGORITHM` | `2` (zlib) | MoltenVK menyimpan source MSL dalam bentuk terkompresi | Sedikit CPU saat shader dikompilasi |

Tidak ada pengaturan grafis atau audio yang diturunkan.

## `Documents/ios_env.txt` (opsional)

Satu `NAME=value` per baris, `#` untuk komentar. Hanya `MHGU_*` dan `MVK_CONFIG_*`. Dibaca saat startup (tutup app dulu).

```
# Bandingkan A/B: matikan profil
# MHGU_IOS_MEM_PROFILE=off
# Interval baris [ios-mem], detik (bawaan 30)
# MHGU_IOS_MEM_LOG=5

# OPSIONAL, MENURUNKAN KUALITAS TEKSTUR (hanya GPU tanpa BC, yaitu sebelum A17 Pro):
# tekstur 3D ber-mipmap besar kehilangan level terbesarnya (sekitar 1/4 memori)
# MHGU_RAM_MB=4608
# lebih agresif: yang >= 512 px kehilangan dua level (sekitar 1/16)
# MHGU_RAM_MB=3000
```

iPhone 4 GB sudah mendapat pengurangan satu level secara bawaan, jadi `4608` hanya berarti untuk perangkat 6 GB.
Low-end mode di menu game juga mengurangi tekstur (dan hal lain).

## Membaca log (`Documents/log.txt`)

- `[ios-mem] RAM ... BC textures: no` — tekstur didekode di CPU.
- `[ios-mem] ... footprint X MB ... limit about Y MB` — `X` adalah angka yang dihitung Jetsam; `Y - X` sisa ruang.
  Jika `Y` kira-kira sama dengan dan tanpa entitlement `increased-memory-limit`, entitlement-nya tidak aktif.
- `[vk] device memory: none set aside` — profil aktif.

## Belum ditangani

Renderer tidak pernah mengembalikan staging chunk yang menganggur di iOS, dan memory warning tidak dapat menyentuh pool
renderer dari lapisan platform (hanya halaman kosong `malloc` yang dikembalikan). Itu perlu perubahan di renderer.
