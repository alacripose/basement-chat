'use strict';

fetch('./identity.json', { cache: 'no-store' }).then(function (response) {
  return response.json();
}).then(function (data) {
  document.getElementById('state').textContent = data.origin || '';
  document.getElementById('sha256').textContent = 'sha256 ' + (data.fingerprint_sha256 || 'unavailable');
  document.getElementById('blake3').textContent = data.blake3_der || 'blake3 unavailable';
  document.getElementById('san').textContent = data.subject_alt_name || '';
  document.getElementById('file').textContent = data.certificate_file || 'file path unknown';
}).catch(function () {
  document.getElementById('state').textContent = 'identity unreadable';
});
