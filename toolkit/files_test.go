package main

import (
	"bytes"
	"errors"
	"fmt"
	"testing"
)

// 用内存盘模拟页写入, 可以在最后一页提交前中断, 不用反复擦实板.
func TestESPDirectory(t *testing.T) {
	raw := bytes.Repeat([]byte{255}, sectorCount*sectorSize)
	cut := false
	disk := espDisk(func(cmd byte, p []byte) ([]byte, error) {
		if cmd != 0x5b || len(p) < 3 {
			t.Fatal("错误的访问命令")
		}
		at := (int(p[1])*256 + int(p[2])) * 256
		switch p[0] {
		case 0:
			return bytes.Clone(raw[at : at+256]), nil
		case 1:
			if cut && at < 2*sectorSize && at%sectorSize == 0 {
				return nil, errors.New("模拟断电")
			}
			copy(raw[at:], p[3:])
		case 2:
			copy(raw[at:], bytes.Repeat([]byte{255}, sectorSize))
		}
		return nil, nil
	})
	do := func(op string, a labArgs) any {
		t.Helper()
		value, err := disk.files(op, a)
		if err != nil {
			t.Fatal(err)
		}
		return value
	}
	test := labArgs{Name: "项目/a.bin", Content: bytes.Repeat([]byte{123}, 70273)}
	do("fileSave", test)
	for i := 0; i < 25; i++ {
		do("fileSave", labArgs{Name: fmt.Sprintf("notes/%d", i), Content: []byte{}})
	}
	for _, name := range []string{"../a", "x//b", "文件/./a", "/absolute", "项目/a.bin", "b\\c", "a\n"} {
		if _, err := disk.files("fileSave", labArgs{Name: name, Content: []byte{1}}); err == nil {
			t.Fatal(name)
		}
	}
	cut = true
	if _, err := disk.files("fileSave", labArgs{Name: test.Name, Content: []byte{9}, Overwrite: true}); err == nil {
		t.Fatal("未中断")
	}
	cut = false
	if !bytes.Equal(do("fileLoad", test).(object)["Content"].([]byte), test.Content) {
		t.Fatal("提交前断电损坏原文件")
	}
	do("fileRename", labArgs{Name: test.Name, NewName: "b"})
	do("fileDelete", labArgs{Name: "b"})
	if do("fileSystem", labArgs{}).(object)["Free"] != fileSize {
		t.Fatal("没有回收空间")
	}
	d, _ := disk.mount()
	raw[d.bank*sectorSize+4] ^= 1
	if len(do("fileList", labArgs{}).([]fileInfo)) != 26 {
		t.Fatal("没有回退到旧目录")
	}
	raw[2*sectorSize] ^= 1
	if _, err := disk.files("fileLoad", labArgs{Name: "b"}); err == nil {
		t.Fatal("应拒绝损坏的文件")
	}
}
