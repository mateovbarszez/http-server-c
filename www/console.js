const output = document.querySelector('pre');
const form = document.querySelector('form');
let pending;

async function send(path, body) {
  // Ignore late replies when another request has already started.
  if (pending) pending.abort();
  const controller = new AbortController();
  pending = controller;
  const method = body === undefined ? 'GET' : 'POST';
  const request = method + ' ' + path;
  output.textContent = request;
  try {
    const reply = await fetch(path, { method, body, signal: controller.signal, cache: 'no-store' });
    const text = await reply.text();
    if (pending !== controller) return;
    const lines = [request, reply.status + ' ' + reply.statusText];
    for (const [name, value] of reply.headers) lines.push(name + ': ' + value);
    output.textContent = lines.join('\n') + '\n\n' + text;
  } catch (error) {
    if (!controller.signal.aborted) output.textContent = request + '\nNo reply';
  }
}

for (const link of document.querySelectorAll('nav a')) {
  link.addEventListener('click', event => {
    if (event.ctrlKey || event.metaKey || event.shiftKey || event.altKey) return;
    event.preventDefault();
    send(link.pathname);
  });
}
form.addEventListener('submit', event => {
  event.preventDefault();
  send('/echo', form.elements.message.value);
});
form.hidden = false;
