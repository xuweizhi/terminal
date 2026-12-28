// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

'use strict';
const { Server, utils } = require('ssh2');
const { STATUS_CODE: status, OPEN_MODE: mode } = utils.sftp;
const { createHash, randomBytes } = require('node:crypto');
const { spawn } = require('node:child_process');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

// The client can only access this in-memory tree. Never map a remote
// filename to the machine's filesystem.
const input = randomBytes(256 * 1024 + 19);
const files = new Map([['/empty', Buffer.alloc(0)], ['/fail-read', input]]);
const attempts = [];
const key = utils.generateKeyPairSync('rsa', { bits: 2048 });
const fingerprint = 'SHA256:' + createHash('sha256').update(utils.parseKey(key.public).getPublicSSH()).digest('base64').replace(/=+$/, '');
const password = randomBytes(24).toString('hex');
const uploaded = '/资料 1/测试 data.bin';

function serve(sftp) {
    const handles = new Map();
    let seq = 0;
    const open = (id, name) => {
        const handle = String(++seq);
        handles.set(handle, { name, page: 0 });
        sftp.handle(id, Buffer.from(handle));
    };
    const entry = (filename, folder = false, attrs = {}) => ({
        filename, longname: filename, attrs: { mode: folder ? 0o40700 : 0o100600, ...attrs },
    });
    sftp.on('error', () => {});
    // Deliberately leave channel EOF unacknowledged. The next queued
    // transfer must not wait for the full network timeout.
    sftp.on('OPENDIR', (id, name) => {
        if (name !== '/' && name !== '/资料 1') return sftp.status(id, status.PERMISSION_DENIED);
        open(id, name);
    });
    sftp.on('READDIR', (id, handle) => {
        const directory = handles.get(handle.toString());
        const page = directory.page++;
        if (directory.name === '/') {
            if (!page) return sftp.name(id, [entry('.', true), entry('..', true), entry('资料 1', true)]);
            if (page === 1) return sftp.name(id, [entry('empty', false, { size: 0, atime: 1700000001, mtime: 1700000000 }), entry('../bad'), entry('a\\b'), entry('a\nb')]);
        } else if (!page && files.has(uploaded)) {
            return sftp.name(id, [entry('测试 data.bin', false, { size: files.get(uploaded).length })]);
        }
        sftp.status(id, status.EOF);
    });
    sftp.on('OPEN', (id, name, flags) => {
        if (flags & mode.WRITE) {
            assert.ok(flags & mode.EXCL);
            assert.ok(flags & mode.CREAT);
            if (files.has(name)) return sftp.status(id, status.FAILURE);
            files.set(name, Buffer.alloc(0));
        } else if (!files.has(name)) {
            return sftp.status(id, status.NO_SUCH_FILE);
        }
        open(id, name);
    });
    sftp.on('WRITE', (id, handle, offset, data) => {
        const { name } = handles.get(handle.toString());
        if (name === '/fail-write' && offset) return sftp.status(id, status.FAILURE);
        const previous = files.get(name);
        assert.equal(offset, previous.length);
        files.set(name, Buffer.concat([previous, data]));
        sftp.status(id, status.OK);
    });
    sftp.on('FSTAT', (id, handle) => {
        const { name } = handles.get(handle.toString());
        if (name === '/unknown-size') return sftp.attrs(id, {});
        const size = files.get(name).length;
        sftp.attrs(id, { size: name === '/growing' ? size - 1 : size });
    });
    sftp.on('READ', (id, handle, offset, size) => {
        const { name } = handles.get(handle.toString());
        if (name === '/truncated' && offset) return sftp.status(id, status.EOF);
        if (name === '/fail-read' && offset) return sftp.status(id, status.FAILURE);
        const file = files.get(name);
        if (offset >= file.length) return sftp.status(id, status.EOF);
        sftp.data(id, file.subarray(offset, offset + size));
    });
    sftp.on('REMOVE', (id, name) => {
        files.delete(name);
        sftp.status(id, status.OK);
    });
    sftp.on('CLOSE', (id, handle) => {
        assert.ok(handles.delete(handle.toString()));
        sftp.status(id, status.OK);
    });
}

// ssh2 advertises group exchange but does not implement it in server mode.
const server = new Server({
    hostKeys: [key.private],
    algorithms: { kex: ['diffie-hellman-group14-sha256'] },
}, client => {
    client.on('error', () => {});
    client.on('authentication', ctx => {
        if (ctx.method !== 'password') return ctx.reject(['password']);
        const ok = ctx.username === 'fixture' && ctx.password === password;
        attempts.push(ok);
        if (ok) ctx.accept();
        else ctx.reject(['password']);
    });
    client.on('ready', () => client.on('session', accept => accept().on('sftp', start => serve(start()))));
});
server.listen(0, '127.0.0.1', () => {
    const cwd = fs.mkdtempSync(path.join(process.cwd(), 'sftp-'));
    fs.writeFileSync(path.join(cwd, 'input.bin'), input);
    fs.writeFileSync(path.join(cwd, 'empty'), '');
    const child = spawn(process.argv[2], [String(server.address().port), fingerprint],
        { cwd, windowsHide: true, stdio: ['pipe', 'inherit', 'inherit'], timeout: 45000 });
    child.stdin.end(password + '\n');
    child.on('close', code => {
        server.close();
        try {
            assert.equal(code, 0);
            assert.deepEqual(attempts, [false, true], 'unexpected password attempts');
            assert.ok(files.get(uploaded)?.equals(input));
            assert.equal(files.has('/fail-write'), false, 'partial remote file');
            assert.deepEqual(fs.readdirSync(path.join(cwd, 'vault')), []);
            console.log('PASS server confirmed 1 rejected + 1 accepted password, exact uploaded bytes, cleanup');
        } finally {
            fs.rmSync(cwd, { recursive: true, force: true });
        }
    });
});
