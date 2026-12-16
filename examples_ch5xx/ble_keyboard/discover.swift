// macOS discovery smoke test. No connection, identifier output or key events.
import Foundation
import CoreBluetooth

final class Discovery: NSObject, CBCentralManagerDelegate {
    private var manager: CBCentralManager!
    private let target: String

    init(target: String) {
        self.target = target
        super.init()
        manager = CBCentralManager(delegate: self, queue: .main,
            options: [CBCentralManagerOptionShowPowerAlertKey: false])
    }

    func centralManagerDidUpdateState(_ central: CBCentralManager) {
        switch central.state {
        case .poweredOn:
            print("Bluetooth powered on, waiting for the test keyboard")
            central.scanForPeripherals(withServices: nil)
        case .unknown, .resetting:
            break
        case .unauthorized:
            print("Bluetooth discovery permission unavailable")
            exit(2)
        default:
            print("Bluetooth unavailable")
            exit(3)
        }
    }

    func centralManager(_ central: CBCentralManager, didDiscover peripheral: CBPeripheral,
                        advertisementData ad: [String: Any], rssi RSSI: NSNumber) {
        guard ad[CBAdvertisementDataLocalNameKey] as? String == target else { return }
        guard (ad[CBAdvertisementDataIsConnectable] as? NSNumber)?.boolValue == true else {
            print("Keyboard advertised without a connectable flag")
            return
        }
        let services = (ad[CBAdvertisementDataServiceUUIDsKey] as? [CBUUID]) ?? []
        print("Advertised HID=\(services.contains(CBUUID(string: "1812"))) battery=\(services.contains(CBUUID(string: "180F")))")
        central.stopScan()
        print("PASS macOS CoreBluetooth discovered connectable \(target)")
        exit(0)
    }
}

let discovery = Discovery(target: CommandLine.arguments.dropFirst().first ?? "CH32fun Open")
DispatchQueue.main.asyncAfter(deadline: .now() + 20) {
    if CBManager.authorization == .notDetermined {
        print("Inconclusive: Bluetooth permission is pending")
        exit(2)
    }
    print("No matching connectable keyboard discovered within 20 seconds")
    exit(1)
}
RunLoop.main.run()
