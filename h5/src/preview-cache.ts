type Preview = {key: string; name: string; png: string};
function openCache(): Promise<IDBDatabase> {
  return new Promise((resolve, reject) => {
    const request = indexedDB.open('msp-image-previews', 1);
    request.onupgradeneeded = () => request.result.createObjectStore('images', {keyPath: 'key'});
    request.onsuccess = () => resolve(request.result);
    request.onerror = () => reject(request.error);
    request.onblocked = () => reject(new Error('Preview database blocked'));
  });
}
export async function savePreview(hardware: string, id: number, name: string, png: string): Promise<boolean> {
  if (!hardware || !id || !png.startsWith('data:image/png;base64,') || png.length > 2_000_000) return false;
  let db: IDBDatabase | undefined;
  try {
    db = await openCache();
    await new Promise<void>((resolve, reject) => {
      const transaction = db!.transaction('images', 'readwrite');
      transaction.objectStore('images').put({key: `${hardware}:${id}`, name, png} satisfies Preview);
      transaction.oncomplete = () => resolve();
      transaction.onerror = () => reject(transaction.error);
      transaction.onabort = () => reject(transaction.error);
    });
    return true;
  } catch { return false; } finally { db?.close(); }
}
export async function readPreview(hardware: string, id: number, name: string): Promise<string | null> {
  let db: IDBDatabase | undefined;
  try {
    db = await openCache();
    const value = await new Promise<Preview | undefined>((resolve, reject) => {
      const request = db!.transaction('images').objectStore('images').get(`${hardware}:${id}`);
      request.onsuccess = () => resolve(request.result);
      request.onerror = () => reject(request.error);
    });
    return value?.name === name && value.png.startsWith('data:image/png;base64,') && value.png.length <= 2_000_000 ? value.png : null;
  } catch { return null; } finally { db?.close(); }
}
