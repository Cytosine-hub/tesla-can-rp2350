// SPDX-License-Identifier: GPL-3.0-or-later
// Local Tesla BLE navigation reader. Only the explicit pair operation asks for
// enrollment. The read operation only requests the infotainment drive state.
package main

import (
	"context"
	"crypto/ecdh"
	"crypto/rand"
	"crypto/sha256"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"math"
	"os"
	"path/filepath"
	"regexp"
	"strings"
	"time"

	"github.com/teslamotors/vehicle-command/pkg/connector/ble"
	"github.com/teslamotors/vehicle-command/pkg/protocol"
	"github.com/teslamotors/vehicle-command/pkg/protocol/protobuf/carserver"
	"github.com/teslamotors/vehicle-command/pkg/protocol/protobuf/keys"
	"github.com/teslamotors/vehicle-command/pkg/protocol/protobuf/universalmessage"
	"github.com/teslamotors/vehicle-command/pkg/protocol/protobuf/vcsec"
	"github.com/teslamotors/vehicle-command/pkg/vehicle"
	"google.golang.org/protobuf/encoding/protowire"
	"google.golang.org/protobuf/proto"
)

type route struct {
	Active  bool     `json:"active"`
	Km      *float64 `json:"km,omitempty"`
	Minutes *float64 `json:"minutes,omitempty"`
	Percent *float64 `json:"arrival_percent,omitempty"`
}

func value(v float64, max float64) *float64 {
	if math.IsNaN(v) || math.IsInf(v, 0) || v < 0 || v > max {
		return nil
	}
	return &v
}
func extract(s *carserver.DriveState) route {
	name := strings.TrimSpace(s.GetActiveRouteDestination())
	// On this Model 3 the destination coordinates and arrival state of
	// charge can persist after "End trip". Neither proves a route is active.
	r := route{}
	if s.GetOptionalActiveRouteMinutesToArrival() != nil {
		r.Minutes = value(float64(s.GetActiveRouteMinutesToArrival()), 1e5)
	}
	if s.GetOptionalActiveRouteMilesToArrival() != nil {
		r.Km = value(float64(s.GetActiveRouteMilesToArrival())*1.609344, 1e5)
	}
	if s.GetOptionalActiveRouteEnergyAtArrival() != nil {
		r.Percent = value(float64(s.GetActiveRouteEnergyAtArrival()), 100)
	}
	r.Active = (r.Km != nil || r.Minutes != nil) && (name != "" || (r.Km != nil && *r.Km > 0) || (r.Minutes != nil && *r.Minutes > 0))
	if !r.Active {
		return route{}
	}
	return r
}

func monitorKey(dir string, pair bool) (protocol.ECDHPrivateKey, error) {
	path := filepath.Join(dir, "monitor.key")
	if _, err := os.Lstat(path); errors.Is(err, os.ErrNotExist) && pair {
		secret, err := ecdh.P256().GenerateKey(rand.Reader)
		if err != nil {
			return nil, err
		}
		f, err := os.OpenFile(path, os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0600)
		if err != nil {
			return nil, err
		}
		_, err = f.Write(secret.Bytes())
		closeErr := f.Close()
		if err != nil {
			return nil, err
		}
		if closeErr != nil {
			return nil, closeErr
		}
	}
	info, err := os.Lstat(path)
	if err != nil || !info.Mode().IsRegular() || info.Mode().Perm()&0077 != 0 || info.Size() != 32 {
		return nil, errors.New("monitor key missing or unsafe permissions")
	}
	data, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	if _, err = ecdh.P256().NewPrivateKey(data); err != nil {
		return nil, err
	}
	return protocol.UnmarshalECDHPrivateKey(data), nil
}

// Enrollment responses are asynchronous. Listen before starting the normal
// SDK dispatcher, which would consume the uncorrelated NFC notifications.
func awaitEnrollment(in <-chan []byte) error {
	timer := time.NewTimer(75 * time.Second)
	defer timer.Stop()
	for {
		select {
		case <-timer.C:
			return errors.New("enrollment not confirmed within 75 seconds")
		case data, ok := <-in:
			if !ok {
				return errors.New("enrollment connection closed")
			}
			var msg universalmessage.RoutableMessage
			if proto.Unmarshal(data, &msg) == nil && len(msg.GetProtobufMessageAsBytes()) > 0 {
				data = msg.GetProtobufMessageAsBytes()
			}
			var resp vcsec.FromVCSECMessage
			if proto.Unmarshal(data, &resp) != nil || resp.GetCommandStatus() == nil {
				continue
			}
			status := resp.GetCommandStatus()
			entry := status.GetWhitelistOperationStatus()
			fmt.Println(status.GetOperationStatus().String(), entry.GetWhitelistOperationInformation().String())
			switch status.GetOperationStatus() {
			case vcsec.OperationStatus_E_OPERATIONSTATUS_ERROR:
				return errors.New("pairing declined")
			case vcsec.OperationStatus_E_OPERATIONSTATUS_OK:
				if entry != nil && entry.GetOperationStatus() == 0 {
					return nil
				}
			}
		}
	}
}

func run() error {
	dir := flag.String("private", ".deps/tesla-mac/private", "private local directory containing vin and monitor.key")
	fields := flag.Bool("fields", false, "report DriveState field names and unrecognized tag numbers, never field values")
	count := flag.Int("count", 1, "read samples, 1..600 at 3 second intervals")
	flag.Parse()
	op := flag.Arg(0)
	if flag.NArg() != 1 || (op != "pair" && op != "read") || *count < 1 || *count > 600 {
		return errors.New("use pair or read, count 1..600")
	}
	info, err := os.Lstat(*dir)
	if err != nil || !info.IsDir() || info.Mode().Perm()&0077 != 0 {
		return errors.New("private directory must have mode 0700")
	}
	buf, err := os.ReadFile(filepath.Join(*dir, "vin"))
	vin := strings.TrimSpace(string(buf))
	if err != nil || !regexp.MustCompile("^[A-HJ-NPR-Z0-9]{17}$").MatchString(vin) {
		return errors.New("VIN required locally")
	}
	key, err := monitorKey(*dir, op == "pair")
	if err != nil {
		return err
	}
	ctx, cancel := context.WithTimeout(context.Background(), 25*time.Second)
	defer cancel()
	defer ble.CloseAdapter()
	conn, err := ble.NewConnection(ctx, vin)
	if err != nil {
		return fmt.Errorf("BLE connection: %w", err)
	}
	defer conn.Close()
	car, err := vehicle.NewVehicle(conn, key, nil)
	if err != nil {
		return err
	}
	if op == "pair" {
		pub, err := ecdh.P256().NewPublicKey(key.PublicBytes())
		if err != nil {
			return err
		}
		if err = car.SendAddKeyRequestWithRole(ctx, pub, keys.Role_ROLE_VEHICLE_MONITOR, vcsec.KeyFormFactor_KEY_FORM_FACTOR_CLOUD_KEY); err != nil {
			return err
		}
		fmt.Println("MONITOR_REQUEST_SENT")
		return awaitEnrollment(conn.Receive())
	}
	if err = car.Connect(ctx); err != nil {
		return err
	}
	defer car.Disconnect()
	if err = car.StartSession(ctx, []protocol.Domain{protocol.DomainInfotainment}); err != nil {
		return fmt.Errorf("monitor session: %w", err)
	}
	for i := 0; i < *count; i++ {
		if i > 0 {
			time.Sleep(3 * time.Second)
		}
		readCtx, end := context.WithTimeout(context.Background(), 6*time.Second)
		response, err := car.GetState(readCtx, vehicle.StateCategoryDrive)
		end()
		if err != nil {
			return fmt.Errorf("drive state: %w", err)
		}
		s := response.GetDriveState()
		if s == nil {
			return errors.New("drive state unavailable")
		}
		if *fields {
			desc := s.ProtoReflect().Descriptor().Fields()
			for j := 0; j < desc.Len(); j++ {
				if s.ProtoReflect().Has(desc.Get(j)) {
					fmt.Fprintln(os.Stderr, desc.Get(j).Name())
				}
			}
			u := s.ProtoReflect().GetUnknown()
			for len(u) > 0 {
				n, typ, length := protowire.ConsumeField(u)
				if length <= 0 {
					break
				}
				// For local side-by-side comparisons only. Do not output coordinates,
				// strings, or the contents of opaque fields.
				h := sha256.Sum256(u[:length])
				fmt.Fprintf(os.Stderr, "unrecognized tag=%d type=%d len=%d hash=%x\n", n, typ, length, h[:5])
				u = u[length:]
			}
		}
		if err = json.NewEncoder(os.Stdout).Encode(extract(s)); err != nil {
			return err
		}
	}
	return nil
}
func main() {
	if err := run(); err != nil {
		// Keep identifiers out of local command logs.
		safe := regexp.MustCompile("[A-HJ-NPR-Z0-9]{17}|S[0-9a-fA-F]{16}C").ReplaceAllString(err.Error(), "[private]")
		fmt.Fprintln(os.Stderr, safe)
		os.Exit(1)
	}
}
