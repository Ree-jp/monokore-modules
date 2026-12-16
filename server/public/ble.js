// スマホのBluetooth(Web Bluetooth)でモジュールと直接話す。番号は firmware/src/link.cpp と同じ
const SERVICE = "6d6f6e6f-6b6f-7265-8000-000000000001";
const INFO = "6d6f6e6f-6b6f-7265-8000-000000000002";
const DATA = "6d6f6e6f-6b6f-7265-8000-000000000003";
const CMD = "6d6f6e6f-6b6f-7265-8000-000000000004";
const CERT = "6d6f6e6f-6b6f-7265-8000-000000000005";
const NETS = "6d6f6e6f-6b6f-7265-8000-000000000006";

const decode = (v) => JSON.parse(new TextDecoder().decode(v));

export const supported = () => "bluetooth" in navigator;

export class Module {
  #info; #cmd; #cert; #nets; #device; #waiting = null; #tail = Promise.resolve();
  onvalues = () => {};
  onclose = () => {};

  static async find() {
    const device = await navigator.bluetooth.requestDevice({ filters: [{ services: [SERVICE] }, { namePrefix: "mono-" }], optionalServices: [SERVICE] });
    const m = new Module();
    m.#device = device;
    device.addEventListener("gattserverdisconnected", () => {
      m.#waiting?.reject(new Error("接続が切れました"));
      m.onclose();
    });
    const svc = await (await device.gatt.connect()).getPrimaryService(SERVICE);
    m.#info = await svc.getCharacteristic(INFO);
    m.#cmd = await svc.getCharacteristic(CMD);
    m.#cert = await svc.getCharacteristic(CERT);
    m.#nets = await svc.getCharacteristic(NETS);
    const data = await svc.getCharacteristic(DATA);
    data.addEventListener("characteristicvaluechanged", (e) => m.#receive(decode(e.target.value)));
    await data.startNotifications();
    return m;
  }

  #receive(d) {
    if (d.t === "data") this.onvalues(d.v);
    else if (d.t === "ack" && this.#waiting) d.ok ? this.#waiting.resolve() : this.#waiting.reject(new Error(d.err));
  }

  // Bluetoothは同時に1つしか送れないので、順番待ちにする
  #queue(job) {
    const p = this.#tail.then(job);
    this.#tail = p.catch(() => {});
    return p;
  }

  info() {
    return this.#queue(async () => decode(await this.#info.readValue()));
  }

  /** 大学のWi-Fiで、信頼してよいか返事を待っている証明書 {sha, name, issuer, until}。なければ {} */
  cert() {
    return this.#queue(async () => decode(await this.#cert.readValue()));
  }

  /** 覚えているWi-Fi [名前, 大学用か, 信頼した証明書の数][]。暗号化した接続で読むので、はじめはペアリングの確認が出る */
  nets() {
    return this.#queue(async () => decode(await this.#nets.readValue()));
  }

  send(cmd) {
    return this.#queue(async () => {
      let timer, fail;
      const ack = new Promise((resolve, reject) => {
        this.#waiting = { resolve, reject };
        fail = reject;
      });
      ack.catch(() => {});
      try {
        await this.#cmd.writeValueWithResponse(new TextEncoder().encode(JSON.stringify(cmd)));
        // はじめての相手だと、上の書き込み中にスマホがペアリングの確認を出す。時間をはかるのは書き終わってから
        timer = setTimeout(() => fail(new Error("返事がありません。近づけてもう一度ためしてください")), 5000);
        await ack;
      } finally {
        clearTimeout(timer);
        this.#waiting = null;
      }
    });
  }

  close() { this.#device.gatt.disconnect(); }
}
